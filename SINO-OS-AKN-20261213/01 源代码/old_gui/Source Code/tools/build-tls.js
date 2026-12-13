// Compile the pinned freestanding client subset. Cache only matching source and flags.
const fs=require('fs'),path=require('path'),crypto=require('crypto');
module.exports=function(root,out,tc,flags,command){
  const dir='third_party/bearssl',src=dir+'/src',inc=dir+'/inc';
  const args=flags.filter(x=>x!=='-Werror').concat('-I'+inc,'-I'+src,
    '-DBR_USE_WIN32_RAND=0','-DBR_USE_WIN32_TIME=0','-DBR_USE_URANDOM=0',
    '-DBR_USE_UNIX_TIME=0','-DBR_USE_GETENTROPY=0','-DBR_AES_X86NI=0',
    '-DBR_SSE2=0','-DBR_RDRAND=1','-fno-ident','-fno-strict-aliasing');
  const files=[src,inc].flatMap(d=>fs.readdirSync(path.join(root,d),{recursive:true})
    .filter(f=>/\.[ch]$/.test(f)).sort().map(f=>path.join(d,f)));
  const gcc=path.join(tc,'gcc.exe');
  const hash=crypto.createHash('sha256').update(JSON.stringify([args,gcc,fs.statSync(gcc).mtimeMs]));
  for(const file of files)hash.update(file).update(fs.readFileSync(path.join(root,file)));
  const cache=path.join(root,'build32','tls'),stamp=path.join(cache,'signature');
  fs.mkdirSync(cache,{recursive:true});
  const key=hash.digest('hex'),sources=files.filter(f=>f.endsWith('.c'));
  const objects=sources.map(f=>path.join(cache,path.basename(f,'.c')+'.o'));
  if(!fs.existsSync(stamp)||fs.readFileSync(stamp,'utf8')!==key||!objects.every(o=>fs.existsSync(o))){
    fs.writeFileSync(stamp,'');
    sources.forEach((file,i)=>command(gcc,[...args,'-c',file,'-o',objects[i]]));
    fs.writeFileSync(stamp,key);
  }
  const client=path.join(out,'tls-client.o');
  command(gcc,[...flags,'-I'+inc,'-c','user/tls.c','-o',client]);
  return [client,...objects];
};
