// A dedicated, newly-created FAT32 exchange image. Never open an existing disk for write.
const fs=require('node:fs');
function create(file) {
  const fd=fs.openSync(file,'wx');
  const put=(sector,b)=>fs.writeSync(fd,b,0,b.length,sector*512);
  try {
    fs.ftruncateSync(fd,81920*512);
    const b=Buffer.alloc(512);
    b.set([235,88,144]);b.write('SINO    ',3);
    b.writeUInt16LE(512,11);b[13]=1;b[14]=32;b[16]=1;b[21]=248;
    b.writeUInt16LE(63,24);b.writeUInt16LE(255,26);
    b.writeUInt32LE(81920,32);b.writeUInt32LE(640,36);b[44]=2;
    b[48]=1;b[50]=6;b[64]=128;b[66]=41;b.writeUInt32LE(0x53494e4f,67);
    b.write('SINO-XFER-1',71);b.write('FAT32   ',82);b.writeUInt16LE(0xaa55,510);
    put(0,b);put(6,b);
    b.fill(0);b.writeUInt32LE(0x41615252,0);b.writeUInt32LE(0x61417272,484);
    b.writeUInt32LE(0xffffffff,488);b.writeUInt32LE(0xffffffff,492);
    b.writeUInt16LE(0xaa55,510);put(1,b);put(7,b);
    const sample=Buffer.alloc(131073);
    for(let i=0;i<sample.length;i++)sample[i]=65+i%26;
    put(673,sample);
    const fat=Buffer.alloc(640*512);
    fat.writeUInt32LE(0xffffff8,0);fat.writeUInt32LE(0xfffffff,4);fat.writeUInt32LE(0xfffffff,8);
    for(let i=3;i<=259;i++)fat.writeUInt32LE(i===259?0xfffffff:i+1,i*4);
    put(32,fat);
    b.fill(0);b.write('SINO-XFER-1');b[11]=8;
    b.write('SAMPLE  TXT',32);b[43]=32;b[58]=3;b.writeUInt32LE(sample.length,60);
    put(672,b);
    return sample;
  } finally {fs.closeSync(fd);}
}
if(require.main===module)create(process.argv[2]);
module.exports={create};
