use encdr::{Encdr, EncdrConfig, Event, LedValue};
use std::{io::{self, BufRead, Write}, sync::mpsc, time::Duration};

fn send(v: serde_json::Value) {
    println!("{}", v);
    let _ = io::stdout().flush();
}
fn blit(p:&mut [u8],frame:&[u8],x0:usize,y0:usize,scale:usize,rows:usize){
    if frame.len()!=1024{return}
    for y in 0..rows.min(64){for x in 0..128{
        if frame[y*16+x/8]&(128>>(x%8))==0{continue}
        for dy in 0..scale{for dx in 0..scale{
            let xx=x0+x*scale+dx;let yy=y0+y*scale+dy;
            if xx<480&&yy<272{let k=(yy*480+xx)*4;p[k..k+4].copy_from_slice(&[190,255,180,255]);}
        }}
    }}
}
// Header cells follow the four physical buttons, not the centred OLED.
fn header(p:&mut [u8],frame:&[u8],first_row:usize,rows:usize){
    if frame.len()!=1024{return}
    const SCALE:usize=2;
    for cell in 0..4 {
        let start=cell*32;
        // Centre each label independently inside its 120px hardware column.
        for row in (0..rows).step_by(10) {
            let count=(rows-row).min(10);
            let mut lo=32;let mut hi=0;
            for y in 0..count{for x in 0..32{
                let sx=start+x;
                if frame[(first_row+row+y)*16+sx/8]&(128>>(sx%8))!=0{lo=lo.min(x);hi=hi.max(x);}
            }}
            if lo==32{continue}
            let x0=cell*120+(120-(hi-lo+1)*SCALE)/2;
            for y in 0..count{for x in lo..=hi{
                let sx=start+x;
                if frame[(first_row+row+y)*16+sx/8]&(128>>(sx%8))==0{continue}
                for dy in 0..SCALE{for dx in 0..SCALE{
                    let xx=x0+(x-lo)*SCALE+dx;let yy=5+(row+y)*SCALE+dy;
                    let k=(yy*480+xx)*4;
                    p[k..k+4].copy_from_slice(&[190,255,180,255]);
                }}
            }}
        }
    }
}
fn clear(p:&mut [u8]){for pixel in p.chunks_exact_mut(4){pixel.copy_from_slice(&[15,24,15,255]);}}
fn rotary(i:usize,delta:i32,mode:usize,bank:usize,fx_banks:[usize;2]){
    let (kind,idx)=if i>4{("encoder",i-5)}else if mode==0{("perfDelta",i-1)}else if mode==1{("mixerDelta",bank*4+i-1)}else{("fxDelta",(mode-2)*8+fx_banks[mode-2]*4+i-1)};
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
// NI monochrome button intensity: dim idle, active, maximum on press.
const LIT_BUTTONS: [&str; 13] = ["top_1","top_2","top_3","top_4","top_5","top_6","top_7","top_8","shift","page_left","page_right","plugin","mixer"];
fn button_brightness(index:usize, pressed:bool, mode:usize)->u8 {
    if pressed {255}
    else if index==mode || (index==11 && mode==0) || (index==12 && mode==1) {127}
    else {34}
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
    let mut left_frames:Vec<Vec<u8>>=Vec::new();
    let mut right_labels:Vec<u8>=Vec::new();let mut mode=0usize;let mut bank=0usize;let mut fx_banks=[0usize;2];
    let sensitivity=std::env::var("MCL_ENCDR_SENSITIVITY").ok().and_then(|v|v.parse::<f32>().ok()).filter(|v|v.is_finite() && *v>=10.0 && *v<=1000.0).unwrap_or(100.0);
    let mut fine=[0.0f32;8];
    let mut owned=false;
    let mut held=[false;38];let mut left_shift=false;
    let mut button_pressed=[false;13];let mut last_light=[None;13];
    loop {
        let control=encdr.has_control(id);
        if owned && !control {
            for (i,h) in held.iter_mut().enumerate(){if *h {
                send(serde_json::json!({"type":"button","id":i,"down":false}));
                if i<4 {send(serde_json::json!({"type":"encoderButton","id":i,"down":false}));}
                *h=false;
            }}
            fine=[0.0;8];left_shift=false;button_pressed=[false;13];last_light=[None;13];
        }
        if control && !owned {dirty=true;left_dirty=true;}
        if control != owned { send(serde_json::json!({"type":"controllerState","state":if control {"connected"} else {"released"}})); }
        owned=control;
        while let Ok(event)=events.try_recv() {
            match event {
                Event::DeviceDisconnected {id:gone,..} if gone==id => return,
                Event::Button {device,name,pressed} if device==id && owned => {
                    if let Some(i)=LIT_BUTTONS.iter().position(|&n|n==&name[..]){button_pressed[i]=pressed;}
                    if name=="shift"{left_shift=pressed;}
                    if ["top_1","top_2","top_3","top_4","page_left","page_right","mixer","plugin"].contains(&&name[..]){
                        if pressed {
                            if left_shift && mode==1 {if let Some(n)=name.strip_prefix("top_").and_then(|v|v.parse::<usize>().ok()).filter(|n|(1..=4).contains(n)){send(serde_json::json!({"type":"mixerMute","id":bank*4+n-1}));continue;}}
                            match name.as_ref(){
                                "top_1"|"plugin"=>mode=0,
                                "top_2"|"mixer"=>{if mode==1{bank=(bank+1)%4;}else{mode=1;}},
                                "top_3"=>{if mode==2{fx_banks[0]^=1;}mode=2;},
                                "top_4"=>{if mode==3{fx_banks[1]^=1;}mode=3;},
                                "page_left"=>{if mode==1{bank=(bank+3)%4;}else if mode>=2{fx_banks[mode-2]^=1;}},
                                "page_right"=>{if mode==1{bank=(bank+1)%4;}else if mode>=2{fx_banks[mode-2]^=1;}},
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
                    }
                }
                Event::EncoderFine {device,name,delta} if device==id && owned => {
                    if let Some(i)=name.strip_prefix("encoder_").and_then(|s|s.parse::<usize>().ok()).filter(|n|(1..=8).contains(n)) {
                        fine[i-1]+=delta*sensitivity;
                        let steps=fine[i-1].trunc() as i32;
                        if steps!=0 {fine[i-1]-=steps as f32;rotary(i,steps,mode,bank,fx_banks);}
                    }
                }
                Event::Encoder {device,name,delta} if device==id && owned => {
                    if let Some(i)=name.strip_prefix("encoder_").and_then(|s|s.parse::<usize>().ok()).filter(|n|(1..=8).contains(n)) {
                        rotary(i,delta,mode,bank,fx_banks);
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
                        if let Ok(v)=serde_json::from_value::<Vec<Vec<u8>>>(msg["frames"].clone()){if v.len()==9&&v.iter().all(|f|f.len()==1024)&&left_frames!=v{left_frames=v;left_dirty=true;}}
                        if let Ok(v)=serde_json::from_value::<Vec<u8>>(msg["rightLabels"].clone()){if v.len()==1024&&right_labels!=v{right_labels=v;dirty=true;}}
                    }
                }
            },
            Err(mpsc::TryRecvError::Empty)=>break,
            Err(mpsc::TryRecvError::Disconnected)=>return,
        }}
        if owned && dirty && encdr.screen_backlog(id)<2 {
            clear(&mut pixels);
            header(&mut pixels,&right_labels,0,20);
            blit(&mut pixels,&frame,48,72,3,64);
            encdr.submit_screen(id,"right",&pixels);
            dirty=false;
        }
        if owned && left_dirty && encdr.screen_backlog(id)<2 {clear(&mut left_pixels);if let Some(f)=left_frames.get(if mode==0{0}else if mode==1{bank+1}else{5+(mode-2)*2+fx_banks[mode-2]}){header(&mut left_pixels,f,48,9);blit(&mut left_pixels,f,48,72,3,40);let x=mode*120;for y in 25..27{for xx in x+12..x+108{let k=(y*480+xx)*4;left_pixels[k..k+4].copy_from_slice(&[190,255,180,255]);}}}encdr.submit_screen(id,"left",&left_pixels);left_dirty=false;}
        if owned {
            for (i,name) in LIT_BUTTONS.iter().enumerate() {
                let value=button_brightness(i,button_pressed[i],mode);
                if last_light[i]!=Some(value) {
                    encdr.set_led(id,name,LedValue::Single(value));
                    last_light[i]=Some(value);
                }
            }
        }
        std::thread::sleep(Duration::from_millis(4));
    }
}
