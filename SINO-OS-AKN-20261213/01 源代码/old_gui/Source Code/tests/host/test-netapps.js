// Opt-in transport checks. No public servers, host adapters or shared disks.
const fs=require('node:fs'),path=require('node:path'),net=require('node:net');
const {spawn}=require('node:child_process'), assert=require('node:assert/strict');
const {QMP}=require('../../tools/qmp');
const {iso,runtime}=require('../../tools/paths');
const qemu=process.env.SINO_QEMU_DIR||path.join(runtime,'QEMU');
const sleep=ms=>new Promise(r=>setTimeout(r,ms));
const guests=[];
const directory=fs.mkdtempSync(path.join(path.dirname(iso),'netapps-'));
async function listen(server) {
  await new Promise((ok,fail)=>server.once('error',fail).listen(0,'127.0.0.1',ok));
  return server.address().port;
}
async function port() {
  const s=net.createServer(),n=await listen(s);
  await new Promise(r=>s.close(r));
  return n;
}
async function guest(id,network,fixture,cpu='qemu32,+rdrand') {
  const cwd=path.join(directory,String(id)+'-'+guests.length);
  fs.mkdirSync(cwd);
  const image=fs.readFileSync(iso);
  if(fixture)fixture(image);
  if(id) require('../../tools/lan-pair').makeGuest(image,id);
  fs.writeFileSync(path.join(cwd,'test.iso'),image);
  const p=await port();
  const disk=fs.openSync(path.join(cwd,'data.img'),'wx');
  fs.ftruncateSync(disk,16777216);
  fs.closeSync(disk);
  const child=spawn(path.join(qemu,'qemu-system-i386w.exe'),[
    '-L',path.relative(cwd,path.join(qemu,'share')).replaceAll('\\','/'),
    '-cpu',cpu,'-rtc','base=utc','-display','none','-m','64M','-boot','d','-cdrom','test.iso',
    '-drive','file=data.img,format=raw,if=ide,index=0',
    '-netdev',network+',id=lan','-device','e1000,netdev=lan,romfile=,mac=52:54:00:11:22:3'+id,
    '-debugcon','file:debug.log','-global','isa-debugcon.iobase=0xe9',
    '-qmp','tcp:127.0.0.1:'+p+',server=on,wait=off'],{cwd,windowsHide:true});
  const g={child,cwd,log:()=>fs.readFileSync(path.join(cwd,'debug.log'),'utf8')};
  guests.push(g);
  let stderr='';
  child.stderr.on('data',b=>stderr+=b);
  for(let i=0;i<200;i++){
    if(child.exitCode!==null)throw Error(stderr);
    try{g.q=await new QMP(p).connect();break;}catch{await sleep(50);}
  }
  assert(g.q,stderr);
  g.wait=async marker=>{
    for(let i=0;i<240;i++){
      if(g.log().includes(marker))return;
      await sleep(50);
    }
    throw Error('Missing '+marker+' in '+cwd+'\n'+g.log().slice(-600));
  };
  g.type=async s=>{
    for(const c of s) {
      const data=({' ':'spc','.':'dot','/':'slash','\n':'ret',':':'semicolon'})[c]||c;
      const keys=(c===':'?['shift',data]:[data]).map(data=>({type:'qcode',data}));
      await g.q.call('send-key',{keys,'hold-time':20});
      await sleep(70);
    }
  };
  g.launch=async app=>{
    await g.wait('SINO desktop ready');
    await sleep(600);
    await g.q.key('f2');
    await sleep(600);
    await g.type('run /boot/'+app+'.snx\n');
    await sleep(600);
  };
  return g;
}
async function browser() {
  let request='';
  const server=net.createServer(socket=>{
    socket.on('error',()=>{});
    socket.on('data',b=>{
      request+=b;
      if(request.includes('\r\n\r\n'))
        socket.end('HTTP/1.0 200 OK\r\nContent-Type: text/html\r\n\r\n<h1>Local</h1>'+ 'text '.repeat(350));
    });
  });
  try {
    const p=await listen(server);
    const b=await guest(0,'user');
    await b.launch('browser');
    await b.type('10.0.2.2:'+p+'/hello\n');
    await b.wait('BROWSER HTTP bytes=');
    const metric=b.log().match(/BROWSER HTTP bytes=(\d+) rows=(\d+)/);
    assert(metric && +metric[1]>1750 && +metric[2]>20,metric?.[0]);
    console.log(metric[0]);
    assert(request.startsWith('GET /hello HTTP/1.0\r\nHost: 10.0.2.2:'+p+'\r\n'));
    console.log('PASS browser HTTP via E1000 / NAT');
  } finally {server.close();}
}
async function https(){
  const tls=require('tls');
  const pki=JSON.parse(require('child_process').execFileSync(process.env.SINO_PYTHON||'python',
    [path.join(__dirname,'tls-fixture.py')],{encoding:'utf8'}));
  const fixture=image=>{
    const hosts=fs.readFileSync(path.join(__dirname,'../../disk32/HOSTS.CFG'));
    const off=image.indexOf(hosts);
    assert(off>=0 && off===image.lastIndexOf(hosts));
    image.fill(10,off,off+hosts.length);
    image.write('sino.test 10.0.2.2\nwrong.test 10.0.2.2\n',off);
    const store=fs.readFileSync(path.join(__dirname,'../../disk32/TLSROOTS.BIN'));
    const pos=image.indexOf(store);
    assert(pos>=0 && pos===image.lastIndexOf(store));
    const root=Buffer.from(pki.root,'base64');
    const dir=image.indexOf('TLSROOTSBIN');
    assert(dir>=0 && image.readUInt32LE(dir+28)===store.length);
    image.writeUInt32LE(root.length+2,dir+28);
    image.writeUInt16LE(root.length,pos);root.copy(image,pos+2);
  };
  let b=await guest(0,'user',fixture);
  await b.launch('browser');
  for(const [kind,name,expected] of [['valid','sino','BROWSER HTTP bytes='],['valid','wrong','TLS error 56'],
      ['expired','sino','TLS error 54'],['unknown','sino','TLS error 62'],
      ['rsa','sino','BROWSER HTTP bytes='],['valid','sino','TLS error 8']]){
    if(expected==='TLS error 8'){
      b=await guest(0,'user',fixture,'qemu32,-rdrand');
      await b.launch('browser');
    }
    const offset=b.log().length;
    let request='';
    const server=tls.createServer({key:kind==='rsa'?pki.rsaKey:pki.key,cert:pki[kind],minVersion:'TLSv1.2',maxVersion:'TLSv1.2',
      ciphers:kind==='rsa'?'ECDHE-RSA-CHACHA20-POLY1305':'ECDHE-ECDSA-AES128-GCM-SHA256'},socket=>{
      socket.on('error',()=>{});
      socket.on('data',data=>{
        request+=data;
        if(request.includes('\r\n\r\n'))socket.end('HTTP/1.0 200 OK\r\nContent-Length: 6\r\n\r\nsecure');
      });
    });
    server.on('tlsClientError',e=>{if(process.env.SINO_TLS_DEBUG)console.log(e.message);});
    try{
      const p=await listen(server);
      await b.type('https://'+name+'.test:'+p+'/tls\n');
      for(let i=0;i<240 && !b.log().slice(offset).includes(expected);i++)await sleep(50);
      assert(b.log().slice(offset).includes(expected),expected+' missing: '+b.log().slice(-450));
      if(expected.startsWith('BROWSER')) {
        assert(b.log().slice(offset).includes('TLS verified'));
        assert(request.startsWith('GET /tls HTTP/1.0\r\nHost: sino.test:'+p+'\r\n'));
      } else assert.equal(request,'');
      console.log('PASS HTTPS '+kind+' '+name+' '+expected);
      await sleep(350);
    }finally{server.close();}
  }
}
async function chat(){
  const p=await port();
  const a=await guest(1,'socket,listen=127.0.0.1:'+p);
  const b=await guest(2,'socket,connect=127.0.0.1:'+p);
  await Promise.all([a.launch('chat'),b.launch('chat')]);
  await a.type('10.0.2.12\nhello\n');
  await Promise.all([a.wait('CHAT ACK'),b.wait('CHAT RX')]);
  await b.type('\nreply\n');
  await Promise.all([b.wait('CHAT ACK'),a.wait('CHAT RX')]);
  console.log('PASS two E1000 guests: UDP exchange and acknowledgements');
}
async function share(){
  const p=await port();
  const a=await guest(3,'socket,listen=127.0.0.1:'+p);
  const b=await guest(4,'socket,connect=127.0.0.1:'+p);
  await Promise.all([a.launch('share'),b.launch('share')]);
  await a.type('10.0.2.14');
  await a.q.key('tab'); await sleep(150);
  await a.type('/boot/sound.snx\n');
  await b.wait('SHARE OFFER');
  await sleep(200);
  assert(!b.log().includes('SHARE SAVED'));
  await b.q.call('send-key',{keys:['ctrl','y'].map(data=>({type:'qcode',data})),'hold-time':35});
  await Promise.all([a.wait('SHARE DONE'),b.wait('SHARE SAVED')]);
  const bytes=fs.readFileSync(path.join(__dirname,'../../build32/user/sound.snx'));
  assert(bytes.length>480 && fs.readFileSync(path.join(b.cwd,'data.img')).includes(bytes));
  console.log('PASS consent and multi-block transfer to disk: '+bytes.length+' bytes');
}
(async()=>{
  try {
    const which=process.argv[2];
    assert(!which || ['chat','browser','share','https'].includes(which));
    if(!which || which==='browser') await browser();
    if(!which || which==='https') await https();
    if(!which || which==='chat') await chat();
    if(!which || which==='share') await share();
  } finally {
    for(const g of guests){
      if(g.q){try{await g.q.call('quit');}catch{}g.q.close();}
      if(g.child.exitCode===null)g.child.kill();
    }
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
