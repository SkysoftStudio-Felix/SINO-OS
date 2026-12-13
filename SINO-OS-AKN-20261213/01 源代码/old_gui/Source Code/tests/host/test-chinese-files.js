const {files,rowPoint,expectNotice}=require('../support/files-test');
const {scene,waitFor}=require('../support/ui-test');
const {terminalText,shellCommand}=require('./test-terminal-replacement');
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path');
const {VM,sleep,root}=require('../../tools/vm-test');
const {volume}=require('../../tools/test-volume');
const vm=new VM('chinese-files-qa',4563),results=[];
const asset=fs.readFileSync(path.join(root,'disk32/UIASSET.BIN')),py=asset.readUInt32LE(44);
function candidates(key){for(let i=0;i<asset.readUInt32LE(py);i++){const at=py+4+i*16;if(asset.subarray(at,at+8).toString().split('\0')[0]!==key)continue;const off=py+asset.readUInt32LE(at+8),n=asset.readUInt16LE(at+12);return Array.from({length:n},(_,j)=>asset.readUInt16LE(off+j*2));}throw Error(key);}
const phonetic={'中':'zhong','文':'wen','件':'jian','你':'ni','好':'hao','新':'xin','名':'ming','称':'cheng','夹':'jia'};
async function chinese(text){for(const ch of text){const key=phonetic[ch],at=candidates(key).indexOf(ch.charCodeAt(0));assert(at>=0,'Missing candidate '+ch);await vm.type(key);for(let page=0;page<Math.floor(at/7);page++)await vm.key('bracket_right');await vm.key(String(at%7+1));}}
async function active(app){if(app===1)return files(vm);let s;for(let i=0;i<40;i++){s=await vm.state();const w=s.windows.find(w=>w.id===s.focus);if(w&&w.app===app)return w;await sleep(50);}assert.fail('Focused application did not appear: '+JSON.stringify(s));}
async function nodePath(p,expected){const b=await vm.memory(vm.symbols.nodes,124*128),nodes=[];for(let i=0;i<128;i++){let n=b.subarray(i*124,(i+1)*124);if(n.readInt32LE(32))nodes[i]={id:i,name:n.subarray(0,32).toString().split('\0')[0],parent:n.readInt32LE(36),dir:n.readInt32LE(40),size:n.readUInt32LE(56),pages:Array.from({length:16},(_,j)=>n.readUInt32LE(60+j*4))};}const full=i=>i?full(nodes[i].parent)+'/'+nodes[i].name:'';const n=nodes.find(n=>n&&full(n.id)===p);assert(n,'Missing '+p);if(expected!==undefined){let chunks=[];for(let i=0;i<Math.ceil(n.size/4096);i++)chunks.push(await vm.memory(n.pages[i],Math.min(4096,n.size-i*4096)));assert.equal(Buffer.concat(chunks).toString(),expected);}return n;}
async function right(x,y){await vm.q.click(x,y,'right');await sleep(80);const s=await vm.state(),w=s.windows.find(w=>w.id===s.focus);if(w?.app!==9)assert.equal(await vm.value('context_open'),1);}
async function context(row){const s=await vm.state(),w=s.windows.find(w=>w.id===s.focus);if(w?.app===9){const labels=(await scene(vm,w)).filter(c=>c.kind===2&&c.x!==181&&c.text==='属性');const last=labels.at(-1);assert(last,'native file context');await vm.click(w.x+last.x+60,w.y+last.y-3-6*28+13+row*28);return;}const x=await vm.value('context_x'),y=await vm.value('context_y');await vm.click(x+70,y+17+row*28);}
async function open(p){await vm.key('ctrl','o');for(const part of p.match(/[\x00-\x7f]+|[^\x00-\x7f]+/g)){const want=part.charCodeAt(0)>127;if(!!(await vm.value('ime_on'))!==want)await vm.key('ctrl','spc');if(want)await chinese(part);else await vm.type(part);}if(await vm.value('ime_on'))await vm.key('ctrl','spc');await vm.key('ret');}
async function filePoint(w,name){return rowPoint(vm,w,name);}
function pass(s){results.push(s);console.log('PASS '+s);}
(async()=>{try{
 await vm.start({fresh:true});
 const ch=asset.readUInt32LE(28);assert(asset.readUInt32LE(ch)>21000);const cursor=asset.readUInt32LE(24);let maxX=0,maxY=0;for(let y=0;y<34;y++)for(let x=0;x<28;x++)if(asset[cursor+(y*28+x)*4+3]>200){maxX=Math.max(maxX,x);maxY=Math.max(maxY,y);}assert(maxX<=16&&maxY<=22);pass('CJK glyph coverage and smaller cursor footprint');
 await right(280,530);await context(0);await vm.key('ctrl','spc');await chinese('中文');await vm.key('ret');await nodePath('/home/user/Desktop/中文');pass('Right-click creates a folder with a Pinyin UTF-8 name');
 await right(280,530);await context(1);await chinese('文件');await vm.key('ctrl','spc');await vm.type('.txt');await vm.key('ret');await active(2);
 await vm.key('ctrl','spc');await chinese('中文');await vm.key('ret');await chinese('你好');await vm.type('wen');await vm.shot('01-pinyin');await vm.key('esc');
 let w=await active(2);assert.equal(w.text,'中文\n你好');await vm.key('left');await vm.key('backspace');assert.equal((await active(2)).text,'中文\n好');await vm.key('ctrl','z');assert.equal((await active(2)).text,'中文\n你好');await vm.key('ctrl','spc');await vm.key('ctrl','s');await nodePath('/home/user/Desktop/文件.txt','中文\n你好');
 w=await active(2);await vm.drag(w.x+20,w.y+88,w.x+54,w.y+88);await vm.key('ctrl','c');await vm.key('ctrl','n');await vm.key('ctrl','v');assert.equal((await active(2)).text,'中文');await vm.key('ctrl','w');await vm.click(404,447);await vm.key('ctrl','w');pass('Chinese text, UTF-8 caret/backspace, undo, mouse selection and clipboard');
 await vm.key('f3');w=await active(2);await vm.key('ctrl','spc');await vm.type('nihao');await vm.click(w.x+65,w.y+145);assert.equal((await active(2)).text,'你好');await vm.type('wenjian');await vm.key('spc');assert.equal((await active(2)).text,'你好文件');await vm.key('ctrl','spc');await vm.key('ctrl','w');await vm.click(404,447);pass('Continuous Pinyin phrases and mouse candidate selection');
 await right(62,268);await vm.shot('02-context-menu');await context(1);await vm.key('ctrl','spc');await chinese('新文件');await vm.key('ctrl','spc');await vm.type('.txt');await vm.key('ret');await nodePath('/home/user/Desktop/新文件.txt','中文\n你好');pass('File context menu renames a Chinese file');
 await vm.drag(62,268,62,170);await nodePath('/home/user/Desktop/中文/新文件.txt','中文\n你好');await assert.rejects(()=>nodePath('/home/user/Desktop/新文件.txt'));pass('Desktop file drops into a real folder');
 await vm.double(62,170);w=await active(1);let pt=await filePoint(w,'新文件.txt');await vm.drag(...pt,800,560);await nodePath('/home/user/Desktop/新文件.txt','中文\n你好');pass('Files window drags a file onto the desktop');
 await vm.key('ctrl','w');await open('/home/user/Desktop');w=await active(1);const count=(await vm.state()).windows.length;pt=await filePoint(w,'中文');await vm.double(...pt);assert.equal((await vm.state()).windows.length,count);assert.equal((await active(1)).folder,(await nodePath('/home/user/Desktop/中文')).id);pass('Double-click navigates folders within the same window');
 await vm.drag(w.x+200,w.y+15,600,85);w=await active(1);await vm.drag(62,268,w.x+230,w.y+150);await nodePath('/home/user/Desktop/中文/新文件.txt','中文\n你好');pass('Desktop file drops into the empty area of a Files window');
 const sourceWindow=w;await open('/home/user/Documents');let other=await active(1);await vm.drag(other.x+200,other.y+15,200,315);other=await active(1);pt=await filePoint(sourceWindow,'新文件.txt');await vm.q.move(...pt);await vm.q.call('input-send-event',{events:[{type:'btn',data:{button:'left',down:true}}]});await vm.q.move(700,250);await sleep(50);await vm.shot('05-file-drag');await vm.q.move(other.x+230,other.y+145);await vm.release(other.x+230,other.y+145);await nodePath('/home/user/Documents/新文件.txt','中文\n你好');pt=await filePoint(other,'新文件.txt');await vm.drag(...pt,sourceWindow.x+230,sourceWindow.y+145);await nodePath('/home/user/Desktop/中文/新文件.txt','中文\n你好');await vm.key('ctrl','w');w=await active(1);pass('Files drag directly between two independent folder windows');
 pt=await filePoint(w,'新文件.txt');await right(...pt);await context(2);await vm.key('ctrl','w');await right(300,550);await context(2);await nodePath('/home/user/Desktop/新文件.txt','中文\n你好');pass('Context-menu copy and paste create a separate real file');
 await vm.drag(62,268,950,680);await nodePath('/home/user/Trash/新文件.txt','中文\n你好');pass('Dragging a file onto Trash moves it to the Trash folder');
 await open('/home/user/Desktop/中文');w=await active(1);pt=await filePoint(w,'新文件.txt');await right(...pt);await context(5);await expectNotice(vm);await vm.key('ret');await nodePath('/home/user/Desktop/中文/新文件.txt');pass('Name conflicts report an error and preserve the source');
 await vm.key('ctrl','w');await vm.drag(62,170,280,400);const folder=await nodePath('/home/user/Desktop/中文');assert((await vm.memory(vm.symbols.desk_x+folder.id*4,4)).readInt32LE()>200);await vm.double(280,400);await active(1);await vm.key('ctrl','w');pass('Desktop icons can be repositioned and opened at their new position');
 await sleep(400);await vm.stop();let saved=volume(path.join(vm.run,'data.img'));assert.equal(saved.current.records.get('/home/user/Trash/新文件.txt').data.toString(),'中文\n你好');await vm.start();await nodePath('/home/user/Desktop/中文/新文件.txt','中文\n你好');await nodePath('/home/user/Trash/新文件.txt','中文\n你好');await open('/home/user/Desktop');await vm.shot('03-chinese-files');pass('Chinese filenames, text and file moves survive an actual reboot');
 await vm.key('ctrl','w');await vm.key('f2');
 const terminal=await waitFor(async()=>(await vm.state()).windows.find(w=>w.title==='SINO Shell'),'native Terminal');
 await waitFor(async()=>(await terminalText(vm,terminal.id,false)).endsWith('gsh:/ $'),'Terminal prompt');
 await vm.type('echo ');await vm.key('ctrl','spc');await vm.type('zhongwen');await vm.key('spc');
 await vm.key('left');await vm.key('backspace');await vm.key('end');await vm.key('ctrl','spc');
 await vm.type(' > /home/user/Desktop/Terminal.txt\n');
 await waitFor(async()=>(await terminalText(vm,terminal.id,false)).includes('published in RAM'),'redirect published');
 await nodePath('/home/user/Desktop/Terminal.txt','文\n');
 await shellCommand(vm,terminal,'cat /home/user/Desktop/Terminal.txt','文\n');
 await vm.shot('04-chinese-terminal');
 pass('Terminal Pinyin input, Unicode line editing, shell output and file creation');
 fs.writeFileSync(path.join(vm.run,'report.json'),JSON.stringify({date:new Date().toISOString(),checks:results},null,2));
 }catch(e){console.error(e);try{console.error(await vm.state());await vm.shot('failure');}catch{}process.exitCode=1;}finally{await vm.stop();}})();
