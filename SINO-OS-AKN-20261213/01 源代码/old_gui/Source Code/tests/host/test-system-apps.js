// Check PCM output and process lifecycle without inspecting graphics.
const fs=require('node:fs'), path=require('node:path'), assert=require('node:assert/strict');
const {VM,sleep}=require('../../tools/vm-test');
async function sound() {
  const vm=new VM('sound-'+Date.now());
  try {
    await vm.start({fresh:true,audioCapture:true});
    assert(vm.log().includes('AUDIO AC97 PCM'));
    await vm.key('f2');
    await sleep(400);
    await vm.type('run /boot/sound.snx\n');
    await sleep(450);
    assert(vm.log().includes('PROCESS start sound.snx'));
    await vm.key('6');
    await sleep(1000);
  } finally {await vm.stop();}
  const b=fs.readFileSync(path.join(vm.run,'audio.wav'));
  assert.equal(b.readUInt32LE(24),48000);
  let peak=0,crossings=0,previous=0;
  for(let i=44;i+4<=b.length;i+=4){
    const sample=b.readInt16LE(i);
    peak=Math.max(peak,Math.abs(sample));
    if(sample>0 && previous<=0)crossings++;
    previous=sample;
  }
  console.log('AC97 peak',peak,'positive crossings',crossings);
  assert(peak>100 && crossings>=100 && crossings<=120,'Expected a quarter second of A4');
  console.log('PASS AC97 PCM');
}
async function tasks(){
  const vm=new VM('task-manager-'+Date.now());
  try {
    await vm.start({fresh:true});
    await vm.key('f2');
    await sleep(400);
    await vm.type('run /boot/spin.snx\n');
    await sleep(300);
    await vm.type('run /boot/tasks.snx\n');
    await sleep(600);
    assert(vm.log().includes('PROCESS start spin.snx') && vm.log().includes('PROCESS start tasks.snx'),vm.log().slice(-400));
    // The shell and its terminal precede the CPU-bound test process.
    for (const key of ['down','down','down','ret']) {await vm.key(key);await sleep(120);}
    assert(!vm.log().includes('termination accepted'));
    await vm.key('ret');
    for(let i=0;i<60&&!vm.log().includes('TASK MANAGER process removed');i++)await sleep(50);
    assert(vm.log().includes('TASK MANAGER termination accepted: spin.snx') &&
           vm.log().includes('TASK MANAGER process removed') && !vm.log().includes('KERNEL PANIC'),vm.log().slice(-450));
    console.log('PASS task manager confirmation and spinner removal');
  } finally {await vm.stop();}
}
async function usb(){
  const vm=new VM('usb-'+Date.now());
  try {
    await vm.start({fresh:true,usbKeyboard:true});
    assert(vm.log().includes('USB UHCI boot keyboard ready'),vm.log().slice(-600));
    for(const key of ['f2',...'run /boot/sound.snx\n']){
      await vm.q.call('send-key',{keys:[{type:'qcode',data:({' ':'spc','/':'slash','.':'dot','\n':'ret'})[key]||key}],'hold-time':45});
      await sleep(key==='f2'?600:110);
    }
    await sleep(500);
    assert(vm.log().includes('PROCESS start sound.snx'),vm.log().slice(-450));
    assert(vm.log().includes('USB HID input active'),'No HID interrupt reports');
    console.log('PASS UHCI keyboard F2 and command');
  } finally {await vm.stop();}
}
(async()=>{
  const which=process.argv[2];
  assert(!which || ['sound','tasks','usb'].includes(which));
  if(!which || which==='sound') await sound();
  if(!which || which==='tasks') await tasks();
  if(!which || which==='usb') await usb();
})().catch(e=>{console.error(e);process.exitCode=1;});
