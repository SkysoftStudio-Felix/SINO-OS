// Build a separate dual-boot CD without changing the BIOS release.
const fs=require('node:fs'), path=require('node:path'), cp=require('node:child_process');
const {bootPayload}=require('../tests/support/iso-boot');
const {BOOT_RESERVED_SECTORS}=require('./boot-layout');
const source=path.resolve(process.argv[2]);
const iso=fs.readFileSync(source);
const cwd=fs.mkdtempSync(path.join(require('node:os').tmpdir(),'sino-efi-'));
const tool=name=>path.join(process.env.SINO_TOOLCHAIN,name+'.exe');
const run=(exe,args)=>cp.execFileSync(exe,args,{cwd,stdio:'inherit'});
function fat16(efi){
  const b=Buffer.alloc(8388608), count=Math.ceil(efi.length/512);
  if(count>16384-163) throw Error('EFI image too large');
  const w=(i,x)=>b.writeUInt16LE(x,i);
  b.set([235,60,144]); b.write('SINO EFI',3); w(11,512); b[13]=1; w(14,1);
  b[16]=2; w(17,512); w(19,16384); b[21]=248; w(22,64); w(24,32);
  w(26,16); b[36]=128; b[38]=41; b.writeUInt32LE(0x53494e4f,39);
  b.write('SINO EFI   FAT16   ',43); w(510,0xaa55);
  for(const f of [512,65*512]){
    w(f,0xfff8); for(let i=1;i<=3;i++) w(f+i*2,65535);
    for(let i=4;i<4+count;i++) w(f+i*2,i===3+count?65535:i+1);
  }
  function entry(i,name,c,size=0){
    b.write(name.padEnd(11),i); b[i+11]=size?32:16; w(i+26,c); b.writeUInt32LE(size,i+28);
  }
  entry(129*512,'EFI',2);
  for(let c=2;c<=3;c++){
    const i=(159+c)*512;
    entry(i,'.',c); entry(i+32,'..',c===2?0:2);
    if(c===2) entry(i+64,'BOOT',3);
    else entry(i+64,'BOOTX64 EFI',4,efi.length);
  }
  efi.copy(b,163*512);
  return b;
}
try{
  fs.writeFileSync(path.join(cwd,'payload.bin'),bootPayload(iso));
  run(tool('gcc'),['-m64','-Os','-ffreestanding','-fno-strict-aliasing','-fno-stack-protector',
    '-fno-asynchronous-unwind-tables','-mno-red-zone','-c',path.join(__dirname,'uefi/start.c'),'-o','start.o']);
  run(path.join(__dirname,'nasm-3.02/nasm.exe'),['-f','win64','-DKERNEL_DWORDS='+(BOOT_RESERVED_SECTORS-9)*128,
    path.join(__dirname,'uefi/enter.asm'),'-o','enter.o']);
  run(tool('ld'),['-mi386pep','--subsystem','10','--image-base','0x6000000','--entry','efi_main',
    '--enable-reloc-section','--no-insert-timestamp','enter.o','start.o','-o','BOOTX64.EFI']);
  const fat=fat16(fs.readFileSync(path.join(cwd,'BOOTX64.EFI')));
  const cat=iso.readUInt32LE(17*2048+71)*2048;
  if(iso.length%2048 || iso[cat+64]) throw Error('Unexpected CD layout');
  iso.set([0x91,0xef,1,0],cat+64); iso[cat+96]=0x88;
  iso.writeUInt16LE(fat.length/512,cat+102); iso.writeUInt32LE(iso.length/2048,cat+104);
  const blocks=(iso.length+fat.length)/2048;
  iso.writeUInt32LE(blocks,16*2048+80); iso.writeUInt32BE(blocks,16*2048+84);
  const out=path.join(path.dirname(source),'SINO-UEFI.iso');
  if(source.toLowerCase()===out.toLowerCase()) throw Error('Use original BIOS ISO');
  fs.writeFileSync(out,Buffer.concat([iso,fat]));
  console.log(out);
}finally{ fs.rmSync(cwd,{recursive:true,force:true}); }
