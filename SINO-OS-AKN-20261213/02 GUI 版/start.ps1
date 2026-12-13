$ErrorActionPreference='Stop'
Set-Location -LiteralPath $PSScriptRoot
$dirs=@($env:SINO_QEMU_DIR,"$env:LOCALAPPDATA\SINO-Fork-QEMU","$env:ProgramFiles\qemu") + ($env:Path -split ';')
foreach($d in $dirs){
 if(!$d){continue}
 foreach($name in 'qemu-system-i386w.exe','qemu-system-i386.exe','qemu-system-x86_64w.exe','qemu-system-x86_64.exe'){
  $exe=Join-Path $d $name
  if(Test-Path -LiteralPath $exe -PathType Leaf){
   $rom=Join-Path $d 'share'
   if(Test-Path "$rom\qemu\bios-256k.bin"){$rom=Join-Path $rom 'qemu'}
   if(!(Test-Path -LiteralPath 'data.img')){
    $f=[IO.File]::Open((Join-Path $PSScriptRoot 'data.img'),'CreateNew')
    try{$f.SetLength(16777216)}finally{$f.Dispose()}
   }
   $opts=@('-L',('"' + $rom + '"'),'-machine','pc','-accel','tcg','-m','128M','-vga','std','-boot','order=d','-rtc','base=utc','-drive','file=data.img,format=raw,if=ide,index=0','-cdrom','SINO.iso','-cpu','qemu32,+rdrand','-netdev','user,id=n','-device','e1000,netdev=n,romfile=','-audiodev','dsound,id=snd','-device','AC97,audiodev=snd')
   Start-Process -FilePath $exe -ArgumentList $opts -WorkingDirectory $PSScriptRoot
   exit 0
  }
 }
}
throw 'Install QEMU for Windows or set SINO_QEMU_DIR.'
