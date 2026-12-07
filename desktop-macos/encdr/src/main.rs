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
fn text(p:&mut [u8],x:usize,y:usize,s:&str,scale:usize){
    // Compact 5x7 uppercase bitmap font, including digits and punctuation.
    let glyphs:[&str;36]=[
    "0E11111F111111","1E11111E11111E","0E11101010110E","1E11111111111E","1F10101E10101F","1F10101E101010","0E11101711110F","1111111F111111","0E04040404040E","0702020212120C","11121418141211","1010101010101F","111B1515111111","11191513111111","0E11111111110E","1E11111E101010","0E11111115120D","1E11111E141211","0F10100E01011E","1F040404040404","1111111111110E","11111111110A04","11111115151B11","11110A040A1111","11110A04040404","1F01020408101F",
    "0E11131519110E","040C040404040E","0E11010204081F","1E01010601111E","02060A121F0202","1F10101E01011E","0E10101E11110E","1F010204080808","0E11110E11110E","0E11110F01010E"];
    for (i,c) in s.chars().take(18).enumerate(){
        let c=c.to_ascii_uppercase();let g=if c.is_ascii_uppercase(){Some(glyphs[(c as u8-b'A') as usize])}else if c.is_ascii_digit(){Some(glyphs[26+(c as u8-b'0') as usize])}else{None};
        for row in 0..7{let bits=if let Some(g)=g{u8::from_str_radix(&g[row*2..row*2+2],16).unwrap_or(0)}else if c=='-'&&row==3{31}else{0};for col in 0..5{if bits&(1<<(4-col))!=0{rect(p,x+i*6*scale+col*scale,y+row*scale,scale,scale,[190,255,180,255]);}}}
    }
}
fn feedback(p:&mut [u8],mode:usize,bank:usize,perf:&[u8;4],names:&[String;4],mixer:&[u16;16]){
    rect(p,0,0,480,272,[15,24,15,255]);
    text(p,12,10,"PERF",2);text(p,132,10,"MIXER",2);text(p,252,10,"BANK -",2);text(p,372,10,"BANK +",2);
    rect(p,mode*120+8,29,100,3,[100,210,130,255]);
    for i in 0..4{
        let x=i*120;let track=bank*4+i;let word=mixer[track];
        let v=if mode==0{perf[i]}else{word as u8};
        let name=if mode==0{if names[i].is_empty(){format!("MACRO {}",i+1)}else{names[i].clone()}}else{format!("TRACK {}",track+1)};
        text(p,x+8,53,&name.chars().take(8).collect::<String>(),2);
        rect(p,x+16,100,88,16,[45,60,45,255]);
        if v<=127{rect(p,x+16,100,v as usize*88/127,16,[100,210,130,255]);digit(p,x+27,145,v/100);digit(p,x+49,145,(v/10)%10);digit(p,x+71,145,v%10);}else{digit(p,x+49,145,255);}
        if mode==1{text(p,x+12,205,match word>>8{0=>"ACTIVE",1=>"MUTED",_=>"OFFLINE"},2);}
    }
    text(p,12,247,if mode==0{"PERFORMANCE"}else{"MIXER LEVEL"},2);
}
fn rotary(i:usize,delta:i32,mode:usize,bank:usize){
    let (kind,idx)=if i>4{("encoder",i-5)}else if mode==0{("perfDelta",i-1)}else{("mixerDelta",bank*4+i-1)};
    send(serde_json::json!({"type":kind,"id":idx,"delta":delta.clamp(-127,127)}));
}
fn button_id(name:&str)->Option<usize>{
    if let Some(n)=name.strip_prefix("top_").and_then(|s|s.parse::<usize>().ok()).filter(|n|(1..=8).contains(n)){return Some(n-1)}
    match name {
        "encoder_main_up"=>Some(13),"encoder_main_left"=>Some(14),
        "encoder_main_down"=>Some(15),"encoder_main_right"=>Some(16),
        "encoder_main_press"=>Some(37),
        "shift"=>Some(12),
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
    let mut names:[String;4]=std::array::from_fn(|_|String::new());
    let mut mixer=[65535u16;16];let mut mode=0usize;let mut bank=0usize;let mut leds=[0u32;16];let mut guide_dirty=true;
    let sensitivity=std::env::var("MCL_ENCDR_SENSITIVITY").ok().and_then(|v|v.parse::<f32>().ok()).filter(|v|v.is_finite() && *v>=10.0 && *v<=1000.0).unwrap_or(100.0);
    let mut fine=[0.0f32;8];
    let mut owned=false;
    let mut held=[false;38];let mut left_shift=false;
    loop {
        let control=encdr.has_control(id);
        if owned && !control {
            for (i,h) in held.iter_mut().enumerate(){if *h {
                send(serde_json::json!({"type":"button","id":i,"down":false}));
                if i<4 {send(serde_json::json!({"type":"encoderButton","id":i,"down":false}));}
                *h=false;
            }}
            fine=[0.0;8];left_shift=false;
        }
        if control && !owned {dirty=true;left_dirty=true;guide_dirty=true;for n in 1..=8 {encdr.set_led(id,&format!("top_{n}"),LedValue::Single(158));}}
        if control != owned { send(serde_json::json!({"type":"controllerState","state":if control {"connected"} else {"released"}})); }
        owned=control;
        while let Ok(event)=events.try_recv() {
            match event {
                Event::DeviceDisconnected {id:gone,..} if gone==id => return,
                Event::Button {device,name,pressed} if device==id && owned => {
                    if name=="shift"{left_shift=pressed;}
                    if ["top_1","top_2","top_3","top_4","page_left","page_right","mixer","plugin"].contains(&&name[..]){
                        if pressed {
                            if left_shift && mode==1 {if let Some(n)=name.strip_prefix("top_").and_then(|v|v.parse::<usize>().ok()).filter(|n|(1..=4).contains(n)){send(serde_json::json!({"type":"mixerMute","id":bank*4+n-1}));continue;}}
                            match name.as_ref(){
                                "top_1"|"plugin"=>mode=0,
                                "top_2"|"mixer"=>mode=1,
                                "top_3"|"page_left"=>bank=(bank+3)%4,
                                "top_4"|"page_right"=>bank=(bank+1)%4,
                                _=>{}
                            }
                            left_dirty=true;
                        }
                        continue;
                    }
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
                        if steps!=0 {fine[i-1]-=steps as f32;rotary(i,steps,mode,bank);}
                    }
                }
                Event::Encoder {device,name,delta} if device==id && owned => {
                    if let Some(i)=name.strip_prefix("encoder_").and_then(|s|s.parse::<usize>().ok()).filter(|n|(1..=8).contains(n)) {
                        rotary(i,delta,mode,bank);
                    }
                }
                _=>{}
            }
        }
        loop { match rx.try_recv(){
            Ok(line)=>{
                if let Ok(bytes)=serde_json::from_str::<Vec<u8>>(&line){if bytes.len()==1024 && bytes!=frame {frame=bytes;dirty=true;}}
                else if let Ok(msg)=serde_json::from_str::<serde_json::Value>(&line){
                    if msg["type"]=="surfaceState" {
                        if let Ok(v)=serde_json::from_value::<[u8;4]>(msg["perf"].clone()){if values!=v{values=v;left_dirty=true;}}
                        if let Ok(v)=serde_json::from_value::<[String;4]>(msg["names"].clone()){if names!=v{names=v;left_dirty=true;}}
                        if let Ok(v)=serde_json::from_value::<[u16;16]>(msg["mixer"].clone()){if mixer!=v{mixer=v;left_dirty=true;}}
                        if let Ok(v)=serde_json::from_value::<[u32;16]>(msg["leds"].clone()){if leds!=v{leds=v;guide_dirty=true;}}
                    }
                }
            },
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
        if owned && left_dirty && encdr.screen_backlog(id)<2 {feedback(&mut left_pixels,mode,bank,&values,&names,&mixer);encdr.submit_screen(id,"left",&left_pixels);left_dirty=false;}
        if owned && guide_dirty {
            let count=if std::env::var("MCL_ENCDR_KEYS").as_deref()==Ok("61"){61}else{49};
            let mut strip=vec![0u8;count];
            for i in 0..16 {let c=leds[i];strip[i]=LedValue::to_ni_palette_byte((c>>16) as u8,(c>>8) as u8,c as u8);}
            encdr.set_led_strip(id,"light_guide",&strip);
            guide_dirty=false;
        }
        std::thread::sleep(Duration::from_millis(4));
    }
}
