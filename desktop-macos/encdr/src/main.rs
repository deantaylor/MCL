use encdr::{Encdr, EncdrConfig, Event, LedValue};
use std::{io::{self, BufRead, Write}, sync::mpsc, time::Duration};

fn send(v: serde_json::Value) {
    println!("{}", v);
    let _ = io::stdout().flush();
}
fn main() {
    let mut encdr = Encdr::new(EncdrConfig::default()).expect("ENCDR initialization");
    let id = encdr.wait_for_controller(&[(0x17cc,0x1610),(0x17cc,0x1620),(0x17cc,0x1630)]).expect("Komplete Kontrol Mk2");
    eprintln!("MCL: Komplete Kontrol connected");
    send(serde_json::json!({"type":"controllerState","state":"connected"}));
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
    let mut clear_left=true;
    let mut blank=vec![0u8;480*272*4];
    for px in blank.chunks_exact_mut(4){px[3]=255;}
    let mut fine=[0.0f32;4];
    let mut owned=false;
    let mut held=[false;8];
    loop {
        let control=encdr.has_control(id);
        if owned && !control {
            for (i,h) in held.iter_mut().enumerate(){if *h {
                send(serde_json::json!({"type":"button","id":i,"down":false}));
                if i<4 {send(serde_json::json!({"type":"encoderButton","id":i,"down":false}));}
                *h=false;
            }}
            fine=[0.0;4];
        }
        if control && !owned {dirty=true;clear_left=true;for n in 1..=8 {encdr.set_led(id,&format!("top_{n}"),LedValue::Single(158));}}
        if control != owned { send(serde_json::json!({"type":"controllerState","state":if control {"connected"} else {"released"}})); }
        owned=control;
        while let Ok(event)=events.try_recv() {
            match event {
                Event::DeviceDisconnected {id:gone,..} if gone==id => return,
                Event::Button {device,name,pressed} if device==id && owned => {
                    if let Some(n)=name.strip_prefix("top_").and_then(|s|s.parse::<usize>().ok()).filter(|n|(1..=8).contains(n)) {
                        let i=n-1;
                        held[i]=pressed;
                        send(serde_json::json!({"type":"button","id":i,"down":pressed}));
                        if i<4 {send(serde_json::json!({"type":"encoderButton","id":i,"down":pressed}));}
                        encdr.set_led(id,name,LedValue::Single(if pressed {255}else{158}));
                    }
                }
                Event::EncoderFine {device,name,delta} if device==id && owned => {
                    if let Some(i)=name.strip_prefix("encoder_").and_then(|s|s.parse::<usize>().ok()).filter(|n|(5..=8).contains(n)) {
                        fine[i-5]+=delta*100.0;
                        let steps=fine[i-5].trunc() as i32;
                        if steps!=0 {fine[i-5]-=steps as f32;send(serde_json::json!({"type":"encoder","id":i-5,"delta":steps.clamp(-127,127)}));}
                    }
                }
                Event::Encoder {device,name,delta} if device==id && owned => {
                    if let Some(i)=name.strip_prefix("encoder_").and_then(|s|s.parse::<usize>().ok()).filter(|n|(5..=8).contains(n)) {
                        send(serde_json::json!({"type":"encoder","id":i-5,"delta":delta.clamp(-127,127)}));
                    }
                }
                _=>{}
            }
        }
        loop { match rx.try_recv(){
            Ok(line)=>{if let Ok(bytes)=serde_json::from_str::<Vec<u8>>(&line){if bytes.len()==1024 && bytes!=frame {frame=bytes;dirty=true;}}},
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
        if owned && clear_left && encdr.screen_backlog(id)<2 {encdr.submit_screen(id,"left",&blank);clear_left=false;}
        std::thread::sleep(Duration::from_millis(4));
    }
}
