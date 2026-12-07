use encdr::{Encdr, EncdrConfig, Event, LedValue};
use std::{io::{self, BufRead, Write}, sync::mpsc, time::Duration};

fn send(v: serde_json::Value) {
    println!("{}", v);
    let _ = io::stdout().flush();
}
fn rect(p:&mut [u8],x:usize,y:usize,w:usize,h:usize,c:[u8;4]){
    for yy in y..(y+h).min(272){for xx in x..(x+w).min(480){let k=(yy*480+xx)*4;p[k..k+4].copy_from_slice(&c);}}
}
fn digit(p:&mut [u8],x:usize,y:usize,n:u8){
    let masks=[0x3f,0x06,0x5b,0x4f,0x66,0x6d,0x7d,0x07,0x7f,0x6f];
    let mask=if n<10{masks[n as usize]}else{0x40};
    for (i,(dx,dy,w,h)) in [(4,0,12,3),(16,3,3,12),(16,18,3,12),(4,30,12,3),(1,18,3,12),(1,3,3,12),(4,15,12,3)].iter().copied().enumerate(){
        if mask&(1<<i)!=0{rect(p,x+dx,y+dy,w,h,[190,255,180,255]);}
    }
}
fn feedback(p:&mut [u8],values:[u8;4]){
    rect(p,0,0,480,272,[15,24,15,255]);
    for (i,v) in values.iter().copied().enumerate(){
        let x=i*120;
        digit(p,x+50,30,(i+1) as u8);
        rect(p,x+16,100,88,16,[45,60,45,255]);
        if v<=127{
            rect(p,x+16,100,v as usize*88/127,16,[100,210,130,255]);
            digit(p,x+27,145,v/100);digit(p,x+49,145,(v/10)%10);digit(p,x+71,145,v%10);
        }else{digit(p,x+49,145,255);}
    }
}
fn button_id(name:&str)->Option<usize>{
    if let Some(n)=name.strip_prefix("top_").and_then(|s|s.parse::<usize>().ok()).filter(|n|(1..=8).contains(n)){return Some(n-1)}
    match name {
        "encoder_main_up"=>Some(13),"encoder_main_left"=>Some(14),
        "encoder_main_down"=>Some(15),"encoder_main_right"=>Some(16),
        "encoder_main_press"=>Some(37),
        "shift"=>Some(12),"page_left"=>Some(14),"page_right"=>Some(16),
        _=>None,
    }
}
fn main() {
    let mut encdr = Encdr::new(EncdrConfig::default()).expect("ENCDR initialization");
    let id = encdr.wait_for_controller(&[(0x17cc,0x1610),(0x17cc,0x1620),(0x17cc,0x1630)]).expect("Komplete Kontrol Mk2");
    eprintln!("MCL: Komplete Kontrol connected");
    send(serde_json::json!({"type":"controllerState","state":"released"}));
    let events = encdr.events().clone();
    let (tx,rx)=mpsc::channel();
    std::thread::spawn(move || {
        for line in io::stdin().lock().lines() {
            if let Ok(line)=line { if tx.send(line).is_err(){break;} } else {break;}
        }
    });
    let mut frame=vec![0u8;1024];
    let mut pixels=vec![0u8;480*272*4];
    let mut dirty=true;
    let mut left_dirty=true;
    let mut left_pixels=vec![0u8;480*272*4];
    let mut values=[255u8;4];
    let sensitivity=std::env::var("MCL_ENCDR_SENSITIVITY").ok().and_then(|v|v.parse::<f32>().ok()).filter(|v|v.is_finite() && *v>=10.0 && *v<=1000.0).unwrap_or(100.0);
    let mut fine=[0.0f32;8];
    let mut owned=false;
    let mut held=[false;38];
    loop {
        let control=encdr.has_control(id);
        if owned && !control {
            for (i,h) in held.iter_mut().enumerate(){if *h {
                send(serde_json::json!({"type":"button","id":i,"down":false}));
                if i<4 {send(serde_json::json!({"type":"encoderButton","id":i,"down":false}));}
                *h=false;
            }}
            fine=[0.0;8];
        }
        if control && !owned {dirty=true;left_dirty=true;for n in 1..=8 {encdr.set_led(id,&format!("top_{n}"),LedValue::Single(158));}}
        if control != owned { send(serde_json::json!({"type":"controllerState","state":if control {"connected"} else {"released"}})); }
        owned=control;
        while let Ok(event)=events.try_recv() {
            match event {
                Event::DeviceDisconnected {id:gone,..} if gone==id => return,
                Event::Button {device,name,pressed} if device==id && owned => {
                    if let Some(i)=button_id(name) {
                        held[i]=pressed;
                        send(serde_json::json!({"type":"button","id":i,"down":pressed}));
                        if i<4 {send(serde_json::json!({"type":"encoderButton","id":i,"down":pressed}));}
                        if name.starts_with("top_") || name=="shift" || name=="page_left" || name=="page_right" {encdr.set_led(id,name,LedValue::Single(if pressed {255}else{158}));}
                    }
                }
                Event::EncoderFine {device,name,delta} if device==id && owned => {
                    if let Some(i)=name.strip_prefix("encoder_").and_then(|s|s.parse::<usize>().ok()).filter(|n|(1..=8).contains(n)) {
                        fine[i-1]+=delta*sensitivity;
                        let steps=fine[i-1].trunc() as i32;
                        if steps!=0 {fine[i-1]-=steps as f32;send(serde_json::json!({"type":"encoder","id":(i-1)%4,"delta":steps.clamp(-127,127)}));}
                    }
                }
                Event::Encoder {device,name,delta} if device==id && owned => {
                    if let Some(i)=name.strip_prefix("encoder_").and_then(|s|s.parse::<usize>().ok()).filter(|n|(1..=8).contains(n)) {
                        send(serde_json::json!({"type":"encoder","id":(i-1)%4,"delta":delta.clamp(-127,127)}));
                    }
                }
                _=>{}
            }
        }
        loop { match rx.try_recv(){
            Ok(line)=>{if let Ok(bytes)=serde_json::from_str::<Vec<u8>>(&line){if bytes.len()==1024 && bytes!=frame {frame=bytes;dirty=true;}}else if let Ok(msg)=serde_json::from_str::<serde_json::Value>(&line){if msg["type"]=="encoderValues" {if let Ok(v)=serde_json::from_value::<[u8;4]>(msg["values"].clone()){if values!=v {values=v;left_dirty=true;}}}}},
            Err(mpsc::TryRecvError::Empty)=>break,
            Err(mpsc::TryRecvError::Disconnected)=>return,
        }}
        if owned && dirty && encdr.screen_backlog(id)<2 {
            for y in 0..272 {for x in 0..480 {
                let on=x>=48 && x<432 && y>=72 && y<264 && {
                    let i=((y-72)/3)*128+(x-48)/3;
                    frame[i/8]&(128>>(i%8))!=0
                };
                let k=(y*480+x)*4;
                pixels[k..k+4].copy_from_slice(if on {&[190,255,180,255]}else{&[15,24,15,255]});
            }}
            encdr.submit_screen(id,"right",&pixels);
            dirty=false;
        }
        if owned && left_dirty && encdr.screen_backlog(id)<2 {feedback(&mut left_pixels,values);encdr.submit_screen(id,"left",&left_pixels);left_dirty=false;}
        std::thread::sleep(Duration::from_millis(4));
    }
}
