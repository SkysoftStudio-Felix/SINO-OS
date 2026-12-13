// Isolated two-machine Ethernet link for LAN Chat. Only private ISO copies
// receive static addresses. No host adapter, forwarding or data disk.
const fs=require('node:fs'),path=require('node:path'),net=require('node:net');
const {spawn}=require('node:child_process');
function makeGuest(image,id) {
  if(![1,2,3,4].includes(id)) throw Error('Invalid private guest ID');
  const cfg=fs.readFileSync(path.join(__dirname,'../disk32/NET.CFG'));
  const offset=image.indexOf(cfg);
  if(offset<0 || image.lastIndexOf(cfg)!==offset) throw Error('Rebuild ISO with current NET.CFG');
  const settings='MODE=STATIC\nIP=10.0.2.1'+id+'\nMASK=255.255.255.0\nGATEWAY=10.0.2.2\nDNS=10.0.2.3\n';
  if(settings.length>cfg.length) throw Error('NET.CFG too short');
  image.fill(10,offset,offset+cfg.length);
  image.write(settings,offset);
  return image;
}
module.exports={makeGuest};

async function start() {
  const base=path.resolve(process.argv[2]),iso=fs.readFileSync(base);
  const qemu=process.env.SINO_QEMU_DIR || path.join(process.env.LOCALAPPDATA,'SINO-Fork-QEMU');
  const exe=path.join(qemu,'qemu-system-i386w.exe');
  if(!fs.existsSync(exe)) throw Error('Set SINO_QEMU_DIR to your QEMU installation');
  const probe=net.createServer();
  await new Promise((resolve,reject)=>probe.once('error',reject).listen(0,'127.0.0.1',resolve));
  const port=probe.address().port;
  await new Promise(resolve=>probe.close(resolve));
  const dir=fs.mkdtempSync(path.join(require('node:os').tmpdir(),'sino-chat-'));
  const children=[];
  try {
    for(const id of [1,2]){
      const file='guest'+id+'.iso';
      fs.writeFileSync(path.join(dir,file),makeGuest(Buffer.from(iso),id));
      const disk=path.join(path.dirname(base),'LAN-'+id+'.img');
      if(!fs.existsSync(disk)){
        const h=fs.openSync(disk,'wx');
        try {fs.ftruncateSync(h,16777216);} finally {fs.closeSync(h);}
      }
      if(fs.statSync(disk).size!==16777216) throw Error('Unexpected LAN disk size');
      const child=spawn(exe,['-L',path.join(qemu,'share'),'-name','SINO LAN 10.0.2.1'+id,
        '-m','64M','-boot','d','-drive','file='+path.join(dir,file)+',media=cdrom,format=raw,readonly=on,if=ide,index=2',
        '-drive','file=LAN-'+id+'.img,format=raw,if=ide,index=0','-vga','std','-machine','pc,vmport=on',
        '-audiodev','dsound,id=snd','-device','AC97,audiodev=snd',
        '-display','gtk,show-menubar=off,show-cursor=off,zoom-to-fit=off',
        '-netdev','socket,id=lan,'+(id===1?'listen':'connect')+'=127.0.0.1:'+port,
        '-device','e1000,netdev=lan,romfile=,mac=52:54:00:11:22:3'+id],
        {cwd:path.dirname(base),stdio:'inherit'});
      children.push(child);
      await new Promise((ok,fail)=>{
        child.once('error',fail);
        child.once('exit',()=>fail(Error('QEMU could not start')));
        setTimeout(ok,1100);
      });
    }
    console.log('Open Files > Applications > LAN Chat or LAN Share on both desktops.');
    console.log('On 10.0.2.11 enter 10.0.2.12, press Enter, type a message and press Enter.');
    await Promise.all(children.map(c=>c.exitCode===null?new Promise(ok=>c.once('exit',ok)):null));
  } finally {
    for(const c of children) if(c.exitCode===null && c.pid) c.kill();
    for(const file of ['guest1.iso','guest2.iso']) fs.rmSync(path.join(dir,file),{force:true,maxRetries:5});
    fs.rmdirSync(dir);
  }
}
if(require.main===module) start().catch(e=>{console.error(e);process.exitCode=1;});
