const fs=require('node:fs'),path=require('node:path'),assert=require('node:assert/strict');
const {VM,sleep}=require('../../tools/vm-test');
function fixture(file,partition) {
  const fd=fs.openSync(file,'wx');
  const start=partition?2048:0,size=81920;
  const put=(sector,b)=>fs.writeSync(fd,b,0,b.length,sector*512);
  try {
    fs.ftruncateSync(fd,(size+start)*512);
    const b=Buffer.alloc(512);
    b.writeUInt16LE(0xaa55,510);
    if(partition){
      b[450]=12;b.writeUInt32LE(start,454);b.writeUInt32LE(size,458);
      put(0,b);b.fill(0,446,510);
    }
    b.set([235,88,144]);b.write('MSDOS5.0',3);
    b.writeUInt16LE(512,11);b[13]=1;b[14]=32;b[16]=1;b[21]=248;
    b.writeUInt32LE(size,32);b.writeUInt32LE(640,36);b[44]=2;
    b[48]=1;b[50]=6;b[66]=41;b.write('FAT32   ',82);
    put(start,b);put(start+6,b);
    const fat=Buffer.alloc(640*512);
    const link=(a,n)=>fat.writeUInt32LE(n,a*4);
    link(0,0xffffff8);link(1,0xfffffff);link(2,0xfffffff);
    const base=start+672;
    link(4,0xfffffff);
    b.fill(0);b.write('SINO import sample: 0123456789');put(base+2,b);
    const pages=9217;
    b.fill(0);b.write('LARGE   TXT');b[11]=32;b[26]=3;b.writeUInt32LE(pages*512,28);
    // The LFN starts at the last slot in the first directory cluster.
    for(let i=1;i<15;i++) b[i*32]=229;
    const alias='SINO~1  TXT',long='中文文稿 - SINO 2026.txt';
    let sum=0;
    for(const c of alias)sum=(((sum>>1)|(sum<<7))+c.charCodeAt(0))&255;
    function part(offset,seq){
      b.fill(255,offset,offset+32);
      b[offset]=seq===2?66:1;
      b[offset+11]=15;b[offset+12]=0;b[offset+13]=sum;
      b.writeUInt16LE(0,offset+26);
      for(const [j,k] of [1,3,5,7,9,14,16,18,20,22,24,28,30].entries()){
        const i=(seq-1)*13+j;
        b.writeUInt16LE(i<long.length?long.charCodeAt(i):i===long.length?0:65535,offset+k);
      }
    }
    part(480,2);put(base,b);
    link(2,6);link(6,0xfffffff);
    b.fill(0);part(0,1);b.write(alias,32);b[43]=32;b[58]=4;b.writeUInt32LE(30,60);
    const directory=Buffer.from(b);
    // A bad checksum must fall back to the alias, even with valid UTF-16.
    b.fill(0);part(0,2);part(32,1);
    b[13]^=1;b[45]^=1;
    b.write('FALLBACKTXT',64);b[75]=32;b[90]=8;
    const utf=Buffer.from('欢迎使用 SINO OS，中文测试。');
    b.writeUInt32LE(utf.length,92);
    b.copy(directory,64,0,96);
    put(base+4,directory);
    link(8,0xfffffff);b.fill(0);utf.copy(b);put(base+6,b);
    for(let i=0;i<pages;i++){
      const cluster=3+i*2;
      link(cluster,i===pages-1?0xfffffff:cluster+2);
      b.fill(32);b.write('Page '+i);put(base+cluster-2,b);
    }
    put(start+32,fat);
  } finally {fs.closeSync(fd);}
}
function partitionCopy(file,sample,overlap=false) {
  const start=2048,size=163840,base=start+1312;
  const fd=fs.openSync(file,'w');
  const put=(n,b)=>fs.writeSync(fd,b,0,b.length,n*512);
  try {
    fs.ftruncateSync(fd,(start+size+1)*512);
    const b=Buffer.alloc(512);
    b[450]=12;b.writeUInt32LE(start,454);b.writeUInt32LE(size,458);
    if(overlap){b[466]=7;b.writeUInt32LE(start+1,470);b.writeUInt32LE(10,474);}
    b.writeUInt16LE(0xaa55,510);put(0,b);
    b.fill(0,446,510);b[0]=235;b[12]=2;b[13]=2;b[14]=32;b[16]=2;b[21]=248;
    b.writeUInt32LE(size,32);b.writeUInt32LE(640,36);b[44]=2;b[48]=1;b[50]=6;
    put(start,b);put(start+6,b);
    const fat=Buffer.alloc(640*512);
    for(let c=0;c<=131;c++)fat.writeUInt32LE(c===0?0xffffff8:c<3||c===131?0xfffffff:c+1,c*4);
    put(start+32,fat);put(start+672,fat);
    b.fill(0);b.write('SAMPLE  TXT');b[11]=32;b[26]=3;b.writeUInt32LE(sample.length,28);
    b.write('SINO0001BIN',32);b[43]=32;
    for(let i=2;i<16;i++)b[32*i]=229;
    put(base,b);put(base+2,sample);
    put(start+size,Buffer.alloc(512,173));
  } finally {fs.closeSync(fd);}
}
async function exchange(mode){
  const copy=mode!=='exchange',overlap=mode==='overlap',peripheral=copy?'copy':mode;
  const vm=new VM('exchange-'+Date.now());
  const file=path.join(vm.run,'fat.img');
  const sample=require('../../tools/exchange-disk').create(file);
  if(copy)partitionCopy(file,sample,overlap);
  if(mode==='fragment'){
    const fd=fs.openSync(file,'r+');
    try {
      const busy=Buffer.alloc(4);busy.writeUInt32LE(0xfffffff);
      for(const sector of [2080,2720])
        for(let c=133;c<390;c+=2)fs.writeSync(fd,busy,0,4,sector*512+c*4);
    } finally {fs.closeSync(fd);}
  }
  const before=copy?fs.readFileSync(file):null;
  async function wait(marker){
    const polls=marker==='EXCHANGE verified' && !copy?4000:350;
    for(let i=0;i<polls && !vm.log().includes(marker);i++){
      assert(!vm.log().includes('EXCHANGE write failed'),vm.log().slice(-400));
      await sleep(50);
    }
    assert(vm.log().includes(marker),vm.log().slice(-650));
  }
  async function launch(){
    await vm.key('f2');await sleep(400);
    await vm.type('run /boot/fatview.snx '+(copy?4:3)+'\n');
    await wait('FAT32 ready');await sleep(250);
  }
  try {
    await vm.start({fresh:true,peripheral});
    await launch();
    if(mode==='manage'){
      const key=async(...args)=>{await vm.key(...args);await sleep(180);};
      const edit=async(k,name,marker)=>{
        await key('ctrl',k);
        await vm.type(name+'\n');
        if(k==='n'){await sleep(250);await vm.type('hello\n');}
        await wait('FAT32 '+marker);
        await sleep(160);
      };
      await edit('f','work','mkdir');
      await key('ret');
      await edit('n','draft.txt','created');
      await edit('n','DRAFT.TXT','duplicate');
      await edit('r','final.txt','renamed');
      await key('backspace');
      await key('down');await key('down');
      await edit('d','','not empty');
      await key('ret');
      await edit('d','','removed');
      await key('backspace');
      await key('down');await key('down');
      await key('ctrl','d');await key('ret');
      await sleep(350);
      assert.equal(vm.log().split('FAT32 removed').length,3,vm.log().slice(-500));
      await vm.stop();
      const img=fs.readFileSync(file),root=(2048+1312)*512,folder=root+130*1024;
      assert.equal(img[root+64],229);
      assert.equal(img.toString('ascii',root+65,root+68),'ORK');
      assert.equal(img[folder+64],229);
      assert.equal(img.toString('ascii',folder+65,folder+75),'INAL   TXT');
      assert.equal(img.readUInt32LE(folder+64+28),5);
      assert.equal(img.readUInt16LE(folder+64+26),133);
      before.write('hello',folder+1024);
      img.copy(before,root+64,root+64,root+96);
      img.copy(before,folder,folder,folder+96);
      assert(before.equals(img),'Unexpected changed bytes or unreclaimed FAT link');
      console.log('PASS nested create, duplicate, rename, nonempty protection, unlink and mirrored reclaim');
      return;
    }
    if(overlap){
      assert(vm.log().includes('FAT32 read-only'));
      await vm.stop();
      assert(before.equals(fs.readFileSync(file)));
      console.log('PASS overlapping MBR remains read-only');
      return;
    }
    await vm.key('ret');await sleep(300);await vm.key('ctrl','s');
    await wait('FAT32 import saved');
    await vm.stop();
    await vm.start({fresh:false,peripheral});
    await wait('STORAGE restored generation');
    await launch();
    await vm.key('ctrl','e');await sleep(350);
    await vm.type('/home/user/Documents/SAMPLE.TXT\n');
    await wait('EXCHANGE verified');
  } finally {await vm.stop();}
  const image=fs.readFileSync(file);
  if(copy){
    const base=(2048+1312)*512,entry=base+512,first=(2048+32)*512;
    before.write('SINO0002BIN',entry);before[entry+11]=32;
    before.writeUInt16LE(132,entry+26);before.writeUInt32LE(sample.length,entry+28);
    const stride=mode==='fragment'?2:1;
    for(let i=0;i<129;i++){
      const c=132+i*stride;
      for(const delta of [0,640*512])
        before.writeUInt32LE(i===128?0xfffffff:c+stride,first+delta+c*4);
      sample.copy(before,base+(c-2)*1024,i*1024,(i+1)*1024);
    }
    assert(before.equals(image),'Unexpected change in partition copy');
    console.log('PASS '+mode+' MBR copy, dual FAT, 1 KiB clusters, duplicate and whole disk comparison');
    return;
  }
  const entry=672*512+64;
  assert.equal(image.toString('ascii',entry,entry+11),'SINO0001BIN');
  assert.equal(image.readUInt32LE(entry+28),sample.length);
  let c=image.readUInt16LE(entry+26)+(image.readUInt16LE(entry+20)<<16);
  for(let pos=0;pos<sample.length;pos+=512){
    assert(c>=260 && c<81250);
    const start=(672+c-2)*512;
    assert(image.subarray(start,start+Math.min(512,sample.length-pos)).equals(sample.subarray(pos,pos+512)));
    c=image.readUInt32LE(32*512+c*4);
  }
  assert(c>=0xffffff8);
  assert(image.subarray(673*512,673*512+sample.length).equals(sample));
  console.log('PASS USB -> home -> cold boot -> USB, exact '+sample.length+' bytes');
}
async function hotplug(fast){
  const vm=new VM((fast?'fastplug-':'hotplug-')+Date.now());
  fixture(path.join(vm.run,'fat.img'),false);
  fixture(path.join(vm.run,'other.img'),true);
  async function wait(marker,n=1){
    for(let i=0;i<180;i++){
      const log=vm.log();
      assert(!log.includes('KERNEL PANIC'),log.slice(-600));
      if(log.split(marker).length>n)return;
      await sleep(50);
    }
    throw Error('Missing '+marker+' #'+n+'\n'+vm.log().slice(-650));
  }
  const add=(driver,id,port,options={})=>vm.q.call('device_add',
    {driver,id,bus:fast?'ehci.0':'uhci.0',port:String(port),...options});
  const remove=id=>vm.q.call('device_del',{id});
  try{
    await vm.start({fresh:true,peripheral:fast?'fastplug':'hotplug'});
    assert(!vm.log().includes('USB UHCI read-only disk ready'));
    if(!fast){
      await add('usb-kbd','kbd',1,{usb_version:1});
      await wait('USB UHCI boot keyboard ready');
    }
    await add('usb-storage','first',2,{drive:'flash'});
    await wait('USB volumes refreshed');
    await wait('FAT32 whole volume detected');
    await vm.key('f2');await sleep(500);
    if(!fast)await wait('USB HID input active');
    await vm.type('run /boot/fatview.snx 3\n');
    await wait('FAT32 ready');
    await remove('first');
    await wait('USB volumes removed');
    await wait('FAT32 mount invalidated');
    await add('usb-storage','second',2,{drive:'other'});
    await wait('USB volumes refreshed',2);
    await wait('FAT32 partition detected');
    await vm.key('esc');await sleep(450);
    await vm.type('run /boot/fatview.snx 4\n');
    await wait('FAT32 ready',2);
    if(fast)await wait('USB EHCI high-speed disk ready',2);
    else {
      await remove('kbd');
      await wait('USB UHCI device removed',2);
      await add('usb-mouse','pointer',1,{usb_version:1});
      await wait('USB UHCI mouse ready');
      await vm.q.call('input-send-event',{events:[{type:'rel',data:{axis:'x',value:18}}]});
      await wait('USB mouse movement');
    }
    await vm.key('ret');await sleep(300);await vm.key('end');
    await wait('FAT32 page hash');
    assert(!vm.log().includes('KERNEL PANIC'));
    console.log(fast?'PASS EHCI boot empty, attach, stale mount invalidation, MBR remount and data read':'PASS empty UHCI boot, concurrent keyboard and disk, removal, stale mount, partition replacement, mouse and disk read');
  }finally{await vm.stop();}
}
function makeGPT(file,mode){
  const {crc32}=require('node:zlib');
  const sectors=2048+81920+2048;
  const fd=fs.openSync(file,'r+');
  const put=(at,b)=>fs.writeSync(fd,b,0,b.length,at*512);
  try{
    fs.ftruncateSync(fd,sectors*512);
    const mbr=Buffer.alloc(512);
    mbr[450]=238;mbr.writeUInt32LE(1,454);mbr.writeUInt32LE(sectors-1,458);
    mbr.writeUInt16LE(0xaa55,510);put(0,mbr);
    const table=Buffer.alloc(16384);
    table.set(Buffer.from('a2a0d0ebe5b9334487c068b6b72699c7','hex'));
    table.fill(11,16,32);
    table.writeUInt32LE(2048,32);table.writeUInt32LE(2048+81920-1,40);
    if(mode==='gptoverlap'){
      table.copy(table,128,0,128);table[144]=12;
    }
    for(const backup of [false,true]){
      const h=Buffer.alloc(512),here=backup?sectors-1:1,entries=backup?sectors-33:2;
      h.write('EFI PART');h.writeUInt32LE(65536,8);h.writeUInt32LE(92,12);
      h.writeUInt32LE(here,24);h.writeUInt32LE(backup?1:sectors-1,32);
      h.writeUInt32LE(34,40);h.writeUInt32LE(sectors-34,48);
      h.fill(7,56,72);h.writeUInt32LE(entries,72);
      h.writeUInt32LE(128,80);h.writeUInt32LE(128,84);
      h.writeUInt32LE(crc32(table),88);h.writeUInt32LE(crc32(h.subarray(0,92)),16);
      if(!backup && mode==='gptbackup')h[16]^=1;
      put(here,h);put(entries,table);
      if(mode==='gptcrc')put(entries+31,Buffer.alloc(512,42));
    }
  }finally{fs.closeSync(fd);}
}
async function dual(){
  const vm=new VM('dual-'+Date.now());
  try{
    for(const name of ['fat.img','other.img']){
      const file=path.join(vm.run,name);
      fixture(file,true);makeGPT(file,'normal');
    }
    await vm.start({fresh:true,peripheral:'dual'});
    const log=vm.log();
    assert(log.includes('AHCI read-only disk') && log.includes('NVMe read-only disk'),log.slice(-800));
    assert.equal(log.split('FAT32 GPT partition detected').length,3,log.slice(-800));
    await vm.key('f2');await sleep(400);
    for(const id of [4,6]){
      await vm.type('run /boot/fatview.snx '+id+'\n');
      await sleep(600);
      assert.equal(vm.log().split('FAT32 read-only').length,id/2,vm.log().slice(-600));
      await vm.key('esc');await sleep(450);
    }
    console.log('PASS simultaneous read-only AHCI and NVMe GPT mounts');
  }finally{await vm.stop();}
}
async function check(peripheral) {
  if(peripheral==='dual')return dual();
  if(peripheral==='hotplug' || peripheral==='fastplug')return hotplug(peripheral==='fastplug');
  if(['exchange','copy','overlap','manage','fragment'].includes(peripheral)) return exchange(peripheral);
  const vm=new VM('media-'+peripheral+'-'+Date.now());
  try {
    const modern=['ahci','nvme'].includes(peripheral),gpt=modern || peripheral.startsWith('gpt');
    const file=path.join(vm.run,'fat.img');
    if(peripheral!=='mouse') fixture(file,gpt || peripheral==='ata');
    if(gpt)makeGPT(file,peripheral);
    const before=gpt?fs.readFileSync(file):null;
    await vm.start({fresh:true,peripheral:gpt && !modern?'ata':peripheral});
    if(gpt){
      const log=vm.log();
      if(modern)assert(log.includes((peripheral==='nvme'?'NVMe':'AHCI')+' read-only disk '),log.slice(-850));
      if(['gptoverlap','gptcrc'].includes(peripheral)){
        assert(log.includes('GPT rejected') && !log.includes('FAT32 GPT partition'),log.slice(-600));
        console.log('PASS '+peripheral+' invalid table rejected');
        return;
      }
      assert(log.includes(peripheral==='gptbackup'?'GPT backup verified':'GPT primary verified'),log.slice(-640));
      assert(log.includes('FAT32 GPT partition detected'),log.slice(-640));
    }
    if(peripheral==='mouse'){
      assert(vm.log().includes('USB UHCI mouse ready'),vm.log().slice(-550));
      await vm.q.call('input-send-event',{events:[{type:'rel',data:{axis:'x',value:20}}]});
      await sleep(350);
      assert(vm.log().includes('USB mouse movement'),vm.log().slice(-400));
      console.log('PASS UHCI mouse report');
      return;
    }
    if(peripheral==='ehci')assert(vm.log().includes('USB EHCI high-speed disk ready'),vm.log().slice(-700));
    assert(vm.log().includes('FAT32 '),vm.log().slice(-650));
    await vm.key('f2');await sleep(350);
    await vm.type('run /boot/fatview.snx '+(gpt || peripheral==='ata'?4:3)+'\n');
    await sleep(650);
    assert(vm.log().includes('FAT32 ready'),vm.log().slice(-450));
    await vm.key('ret');await sleep(300);await vm.key('end');
    const last=Buffer.alloc(512,32);last.write('Page 9216');
    let hash=2166136261;
    for(const byte of last) hash=Math.imul(hash^byte,16777619)>>>0;
    for(let i=0;i<400 && !vm.log().includes('FAT32 page hash');i++)await sleep(50);
    assert(vm.log().includes('FAT32 page hash '+hash),vm.log().slice(-450));
    for(const key of ['backspace','down','ret']){await vm.key(key);await sleep(120);}
    await vm.key('ctrl','s');
    for(let i=0;i<100 && !vm.log().includes('FAT32 import saved');i++)await sleep(50);
    assert(vm.log().includes('FAT32 import saved'),vm.log().slice(-450));
    const saved=fs.readFileSync(path.join(vm.run,'data.img'));
    assert(saved.includes('SINO import sample: 0123456789'));
    assert(saved.includes('中文文稿 - SINO 2026.txt'),'Missing UTF-8 import name');
    async function saveAgain(count){
      await vm.key('ctrl','s');
      for(let i=0;i<80 && vm.log().split('FAT32 import saved').length<=count;i++)await sleep(50);
      assert(vm.log().split('FAT32 import saved').length>count,vm.log().slice(-400));
    }
    await saveAgain(2);
    for(const key of ['backspace','down','ret']){await vm.key(key);await sleep(150);}
    await saveAgain(3);
    const final=fs.readFileSync(path.join(vm.run,'data.img'));
    assert(final.includes('Import-1.bin') && final.includes('FALLBACK.TXT'));
    assert(final.includes('欢迎使用 SINO OS，中文测试。'));
    if(gpt){
      await vm.stop();
      assert(before.equals(fs.readFileSync(file)),'Unexpected source disk modification');
    }
    console.log('PASS '+peripheral+' FAT32 4.5 MiB seek, LFN, duplicate and bad checksum fallback');
  } finally {await vm.stop();}
}
if (require.main!==module) module.exports={fixture,makeGPT};
else (async()=>{
  const names=['ata','mouse','disk','exchange','copy','overlap','manage','fragment','hotplug','ehci','fastplug','ahci','nvme','gptbackup','gptcrc','gptoverlap','dual'];
  if(process.argv[2]){assert(names.includes(process.argv[2]));await check(process.argv[2]);}
  else for(const name of names)await check(name);
})().catch(e=>{console.error(e);process.exitCode=1;});
