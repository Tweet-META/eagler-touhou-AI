import {spawn} from 'node:child_process';
import {access,mkdir,cp,copyFile,readFile,writeFile} from 'node:fs/promises';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
const root=path.resolve(path.dirname(fileURLToPath(import.meta.url)),'..');
const arg=name=>process.argv.find(a=>a.startsWith(`--${name}=`))?.slice(name.length+3);
const source=arg('source'),assets=arg('assets'),sdk=arg('emsdk')??process.env.EMSDK;
if(!source||!assets||!sdk)throw new Error('Required: --source=/eagler-touhou --assets=/TH07 --emsdk=/emsdk');
const thprac=arg('thprac')!=='off';
const unicode=arg('unifont')??process.env.EAGLER_DEVELOPMENT_UNICODE_FONT??path.join(assets,'unifont.otf');
if(thprac)await access(unicode).catch(()=>{throw new Error('THPrac needs --unifont=/path/to/unifont.otf (or --thprac=off)');});
const build=path.join(root,'build/th07'),stage=path.join(build,'source'),deps=path.join(root,'build/deps');
const binary=path.join(build,'web'),output=path.join(root,'web/th07-runtime'),temp=path.join(build,'tmp');
for(const dir of [stage,deps,binary,output,temp])await mkdir(dir,{recursive:true});
const env={...process.env,EM_CONFIG:path.join(sdk,'.emscripten'),EMCC_TEMP_DIR:temp,TEMP:temp,TMP:temp,TMPDIR:temp};
const cmake=arg('cmake')??'cmake',ninja=arg('ninja')??'ninja';
let python=process.env.PYTHON??'python3';
if(process.platform==='win32'){
  const {readdir}=await import('node:fs/promises');
  for(const dir of (await readdir(path.join(sdk,'python'))).reverse()){
    const p=path.join(sdk,'python',dir,'python.exe');try{await access(p);python=p;break;}catch{}
  }
}
function run(cmd,args){return new Promise((resolve,reject)=>{
  const p=spawn(cmd,args,{cwd:root,env,stdio:'inherit',shell:false});
  p.once('error',reject);p.once('exit',c=>c===0?resolve():reject(new Error(`Build command exited ${c}`)));
});}
const pins=[
  ['SDL','libsdl-org/SDL','f87239e71e42da91ca317a12eefb82cfbf3393eb'],
  ['SDL_image','libsdl-org/SDL_image','bec9134a26c7d0f31b36d6083c25296e04cabff5'],
  ['SDL_ttf','libsdl-org/SDL_ttf','a1ce3670aec736ecbf0936c43f2f0cc53aa61e5b'],
  ['freetype','freetype/freetype','526ec5c47b9ebccc4754c85ac0c0cdf7c85a5e9b'],
];
for(const [name,repo,commit] of pins){
  const dest=path.join(deps,name);
  try{await access(path.join(dest,'CMakeLists.txt'));continue;}catch{}
  const response=await fetch(`https://codeload.github.com/${repo}/tar.gz/${commit}`);
  if(!response.ok)throw new Error(`Download ${name}: ${response.status}`);
  const archive=path.join(deps,`${name}.tar.gz`);await writeFile(archive,new Uint8Array(await response.arrayBuffer()));
  await mkdir(dest,{recursive:true});
  await run(python,['-c',
    'import sys,tarfile,pathlib; a,d=sys.argv[1:]; t=tarfile.open(a); members=[m for m in t.getmembers() if m.isfile() or m.isdir()]; [(setattr(m,"name",m.name.split("/",1)[1])) for m in members if "/" in m.name]; t.extractall(d,members=[m for m in members if m.name and "/" not in m.name[:1]],filter="data")',archive,dest]);
}
// Copy the selected title into ignored build output. The source checkout and
// its current branch/unfinished SDL work are never patched by this builder.
await cp(path.join(source,'ports/th07'),stage,{recursive:true,filter:entry=>{
  const rel=path.relative(path.join(source,'ports/th07'),entry).split(path.sep);
  return !rel.some(p=>['.git','build','assets','assets-ogg','vendored','tests','audit'].includes(p));
}});
for(const name of ['SDL','SDL_image','SDL_ttf'])await cp(path.join(deps,name),path.join(stage,'vendored',name),{recursive:true});
await cp(path.join(deps,'freetype'),path.join(stage,'vendored/SDL_ttf/external/freetype'),{recursive:true});
await mkdir(path.join(build,'assets'),{recursive:true});
await copyFile(path.join(assets,'th07.dat'),path.join(build,'assets/th07.dat'));
const font=arg('font')??(process.platform==='win32'?path.join(process.env.WINDIR??'C:/Windows','Fonts/msgothic.ttc'):path.join(assets,'msgothic.ttc'));
await copyFile(font,path.join(build,'assets/msgothic.ttc'));
for(const file of ['AvoidanceHook.hpp','AvoidanceHook.cpp'])await copyFile(path.join(root,'integrations/th07',file),path.join(stage,'src',file));
// Supervisor already owns the common per-seat input commit protocol. Install
// local human/AI lanes there, before its authoritative-lane guard executes.
const supervisor=path.join(stage,'src/Supervisor.cpp');
let supervisorText=(await readFile(supervisor,'utf8')).replaceAll('\r\n','\n');
const sample='        g_CurFrameRawInput = Controller::GetInput();';
if(!supervisorText.includes(sample))throw new Error('TH07 Supervisor input seam changed');
supervisorText='#include "AvoidanceHook.hpp"\n'+supervisorText.replace(sample,sample+'\n        Th07Ai::commitLocal(g_CurFrameRawInput);');
await writeFile(supervisor,supervisorText);
const manager=path.join(stage,'src/GameManager.cpp');
let managerText=(await readFile(manager,'utf8')).replaceAll('\r\n','\n');
const seed='    PracticeRuntime::PrepareStart(*arg);';
if(!managerText.includes(seed))throw new Error('TH07 stage setup seam changed');
const previousClear='    if (!g_GameManager.replay)\n    {\n        shotTypeAndChar = g_GameManager.shotTypeAndCharacter;';
if(!managerText.includes(previousClear))throw new Error('TH07 starting stage seam changed');
managerText='#include "AvoidanceHook.hpp"\n'+managerText.replace(seed,seed+'\n    const bool previewJump = Th07Ai::applyStartingStage();\n    Th07Ai::configureSession();')
  .replace(previousClear,previousClear.replace('if (','if (!previewJump && '));
const practiceStart='    PracticeRuntime::ApplyInitialState(*arg, true);';
if(!managerText.includes(practiceStart))throw new Error('TH07 practice resource setup seam changed');
managerText=managerText.replace(practiceStart,practiceStart+'\n    Th07Ai::resetPracticeResources();');
await writeFile(manager,managerText);
// The upstream non-network lane fallback is unconditional unless NETPLAY is
// enabled. Honour the local override too, so ReplayManager cannot zero P2 or
// advance previous buttons twice. Also record the AI lane for normal playback.
const replayFile=path.join(stage,'src/ReplayManager.cpp');
let replayText=(await readFile(replayFile,'utf8')).replaceAll('\r\n','\n');
const fallback=`#ifdef TH_ENABLE_MULTIPLAYER_GAMEPLAY
#ifdef TH_ENABLE_NETPLAY
    // Netplay installs current/previous logical lanes before the simulation
    // chain starts.  Do not advance them a second time here or edge-triggered
    // player actions would disappear.  The fallback below remains the exact
    // non-netplay multiplayer behavior.
    if (!Netplay::Input::PlayerButtonOverridesActive())
    {
#endif
        for (i32 playerId = 0; playerId < TH07_MULTI_MAX_PLAYERS; ++playerId)
            g_LastFrameGameInputs[playerId] = g_CurFrameGameInputs[playerId];
        g_CurFrameGameInputs[0] = g_CurFrameRawInput;
        for (i32 playerId = 1; playerId < TH07_MULTI_MAX_PLAYERS; ++playerId)
            g_CurFrameGameInputs[playerId] = 0;
#ifdef TH_ENABLE_NETPLAY
    }
#endif`;
if(!replayText.includes(fallback))throw new Error('TH07 replay lane ownership seam changed');
replayText='#include <eagler/netplay/NetplayInput.hpp>\n'+replayText.replace(fallback,`#ifdef TH_ENABLE_MULTIPLAYER_GAMEPLAY
    if (!Netplay::Input::PlayerButtonOverridesActive())
    {
        for (i32 playerId = 0; playerId < TH07_MULTI_MAX_PLAYERS; ++playerId)
            g_LastFrameGameInputs[playerId] = g_CurFrameGameInputs[playerId];
        g_CurFrameGameInputs[0] = g_CurFrameRawInput;
        for (i32 playerId = 1; playerId < TH07_MULTI_MAX_PLAYERS; ++playerId)
            g_CurFrameGameInputs[playerId] = 0;
    }`);
const recording='#if defined(TH_ENABLE_MULTIPLAYER_GAMEPLAY) && defined(TH_ENABLE_NETPLAY)\n    if (MultiplayerGameplay::IsMultiplayer())';
if(!replayText.includes(recording))throw new Error('TH07 multiplayer recording seam changed');
replayText=replayText.replace(recording,'#ifdef TH_ENABLE_MULTIPLAYER_GAMEPLAY\n    if (MultiplayerGameplay::IsMultiplayer())');
await writeFile(replayFile,replayText);
const shellFile=path.join(stage,'resources/shell.html');
let shell=await readFile(shellFile,'utf8');
if(!shell.includes('thpracEnabled: false'))throw new Error('TH07 shell option seam changed');
shell=shell.replace('thpracEnabled: false',`thpracEnabled: ${thprac}`).replace('thpracLocale: "en-US"','thpracLocale: "zh-CN"');
const storageSeam='const saveRoot = params.get("runtimeVariant") === "multiplayer" ? "/savesth07-multiplayer" : "/savesth07";';
if(!shell.includes(storageSeam))throw new Error('TH07 shell storage seam changed');
shell=shell.replace(storageSeam,'const saveRoot = "/savesth07-multiplayer";');
await writeFile(shellFile,shell);
const toCmake=p=>p.replaceAll('\\','/');
const cmakeFile=path.join(stage,'CMakeLists.txt');
await writeFile(cmakeFile,(await readFile(cmakeFile,'utf8'))+`\n# Local avoidance AI experiment\nadd_subdirectory("${toCmake(root)}" ai-core)\ntarget_sources(th07 PRIVATE src/AvoidanceHook.cpp "${toCmake(path.join(source,'common/src/netplay/NetplayProtocol.cpp'))}")\ntarget_link_libraries(th07 PRIVATE eagler::ai)\n`);
await run(cmake,['-S',stage,'-B',binary,'-G','Ninja',`-DCMAKE_MAKE_PROGRAM=${ninja}`,
  `-DCMAKE_TOOLCHAIN_FILE=${path.join(sdk,'upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake')}`,
  `-DEAGLER_COMMON_ROOT=${path.join(source,'common')}`,`-DTH07_ASSET_ROOT=${path.join(build,'assets')}`,
  '-DCMAKE_BUILD_TYPE=Release','-DTH_WEB_SPEED_OPT=ON','-DTH_EXTERNAL_ASSETS=OFF','-DTH_WEB_SHARED_FONT=OFF','-DTH_WEB_MUSIC=BASE',
  '-DTH_ENABLE_NETPLAY=OFF','-DTH_ENABLE_MULTIPLAYER_GAMEPLAY=ON',`-DTH_ENABLE_THPRAC=${thprac?'ON':'OFF'}`,'-DTH_ENABLE_THCRAP=OFF',
  ...(thprac?[`-DTH_UNIFONT_FILE=${path.resolve(unicode)}`]:[]),
  '-DSDL_TESTS=OFF','-DSDL_TEST_LIBRARY=OFF','-DSDLIMAGE_SAMPLES=OFF','-DSDLIMAGE_TESTS=OFF',
  '-DSDLTTF_SAMPLES=OFF','-DSDLTTF_TESTS=OFF','-DSDLTTF_PLUTOSVG=OFF']);
await run(cmake,['--build',binary,'--target','th07','--parallel',arg('jobs')??'6']);
for(const name of ['th07.html','th07.js','th07.wasm','th07.data'])await copyFile(path.join(binary,name),path.join(output,name));
await writeFile(path.join(build,'source.json'),JSON.stringify({game:'th07',source:path.resolve(source),dependencies:pins,assets:path.resolve(assets),thprac,localCoop:true,playerCount:2,netplay:false,borderCountsAsInvulnerability:false,gameExecuted:false},null,2));
console.log('TH07 AI ready: http://127.0.0.1:8144/th07.html');
