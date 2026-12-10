// Temporary command-line controls for bench testing; no physical key bindings.
const [url,op,...args]=process.argv.slice(2);
if(!url||!op){console.error('Usage: node desktop-macos/monome-control.mjs http://127.0.0.1:PORT grid|seq|page|offset|load|save|tonal|release [args]');process.exit(1)}
const u=new URL(url);if(u.protocol!=='http:'||u.hostname!=='127.0.0.1'||!u.port)throw Error('Use printed loopback server URL');
const msg={type:'monomeAction'};
if(op==='grid'||op==='seq')Object.assign(msg,{op:'view',view:op});
else if(op==='page')Object.assign(msg,{op,page:Number(args[0])});
else if(op==='offset')Object.assign(msg,{op,row:Number(args[0])});
else if(op==='load'||op==='save')Object.assign(msg,{op,row:Number(args[0]),mask:args[1]===undefined?65535:Number(args[1])});
else if(op==='tonal')Object.assign(msg,{op,root:Number(args[0]),scale:Number(args[1]),octave:Number(args[2])});
else if(op==='release')Object.assign(msg,{op});
else throw Error('Unknown operation');
for(const [k,v] of Object.entries(msg))if(typeof v==='number'&&!Number.isInteger(v))throw Error('Invalid '+k);
const html=await (await fetch(new URL('/',u))).text();const token=html.match(/const token='([0-9a-f]{48})'/)?.[1];if(!token)throw Error('Cannot read local control token');
const response=await fetch(new URL('/input',u),{method:'POST',headers:{'X-MCL-Token':token,'Content-Type':'application/json'},body:JSON.stringify(msg)});
if(!response.ok)throw Error('Control request failed: '+response.status);
console.log('Submitted (not completion acknowledgement):',msg);
