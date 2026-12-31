import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { createServer } from 'node:http';
import { mkdtemp, rm } from 'node:fs/promises';
import { basename, dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { once } from 'node:events';

const cli = fileURLToPath(new URL('./lamp.ps1',import.meta.url));
const root = resolve(process.cwd());
const scratch = await mkdtemp(join(root,'.lamp-test-'));
let assertions = 0;
async function shell(args,env={}) {
  const cmd=spawn('pwsh',['-NoProfile','-NonInteractive',...args],{
    env:{...process.env,...env},windowsHide:true,stdio:['ignore','pipe','pipe']
  });
  const timer=setTimeout(()=>cmd.kill(),20000);
  let stdout='',stderr='';
  cmd.stdout.on('data',data=>stdout+=data);
  cmd.stderr.on('data',data=>stderr+=data);
  try {
    const [code]=await once(cmd,'close');
    assert.equal(stderr,'');
    assert.doesNotMatch(stdout,/synthetic-private|sample-token|authorization:/i);
    return {code,stdout};
  } finally {clearTimeout(timer);}
}
let response, requests=[];
const server=createServer(async (req,res)=>{
  let body='';
  for await (const chunk of req) body+=chunk;
  assert.equal(req.socket.remoteAddress=== '::1'||req.socket.remoteAddress==='127.0.0.1',true);
  assert.equal(req.headers.authorization,undefined);
  requests.push([req.method,req.url,body]);
  if(response.code===0){req.socket.destroy();return;}
  res.writeHead(response.code,response.code===307?{Location:'/other'}:{});
  res.end(response.text);
});
try {
  server.listen(0,'localhost');
  await once(server,'listening');
  const port=String(server.address().port);
  const local=['-HostName','localhost','-Port',port];
  async function check(action,additional,success,expectedRequest,reply='OK',status=200){
    requests=[];
    response={code:status,text:reply};
    const args=['-File',cli,'-Action',action,'-Json',...additional];
    const {code,stdout}=await shell(args);
    const result=JSON.parse(stdout);
    assert.equal(code,success?0:1,stdout);
    assert.equal(result.ok,success,stdout);
    assert.equal(result.network_attempted,!!expectedRequest);
    assert.deepEqual(requests,expectedRequest?[expectedRequest]:[]);
    assertions++;
    return result;
  }
  await check('Plan',['-Run'],true);
  await check('Status',local,true);
  await check('Toggle',local,true);
  await check('Buzzer',local,false);
  await check('On',[...local,'-TokenFile',join(scratch,'sample-token.dpapi'),'-Run'],false);
  await check('On',['-HostName','lamp.invalid/other','-Run'],false);
  await check('On',['-HostName','127.0.0.1','-Run'],false);
  await check('On',[...local,'-Enabled','1','-Run'],false);
  const args=[...local,'-Run'];
  const state=await check('Status',args,true,['GET','/lamp/get',''],'ON');
  assert.equal(state.state,'ON');
  await check('Status',args,false,['GET','/lamp/get',''],'synthetic-private');
  for(const action of ['On','Off','Toggle']){
    await check(action,args,true,['POST','/lamp/'+action.toLowerCase(),''],'ok!');
  }
  await check('Toggle',args,false,['POST','/lamp/toggle',''],'synthetic-private',307);
  await check('Toggle',args,false,['POST','/lamp/toggle',''],'synthetic-private',503);
  await check('Toggle',args,false,['POST','/lamp/toggle',''],'bad');
  for (const action of ['On','Off','Toggle']){
    await check(action,args,false,['POST','/lamp/'+action.toLowerCase(),''],'',0);
  }
  await check('Status',args,false,['GET','/lamp/get',''],'',0);
  await check('Buzzer',[...args,'-Enabled','1'],false,['POST','/api/buzzer','enabled=1'],'',0);
  for(const mode of ['lampcontroller','rayanlamp']){
    const lamps=await check('Lamps',args,true,['GET','/api/lamps',''],JSON.stringify({
      mode,lamps:[{id:1,name:'synthetic-private',pin:5,state:'ON',enabled:true}],buzzer:true
    }));
    assert.equal(lamps.lamp_count,1);
  }
  await check('Lamps',args,false,['GET','/api/lamps',''],'{}');
  await check('Lamps',args,false,['GET','/api/lamps',''],'x'.repeat(33000));
  for (const enabled of ['0','1']){
    const accepted=await check('Buzzer',[...args,'-Enabled',enabled],true,['POST','/api/buzzer','enabled='+enabled],JSON.stringify({enabled:enabled==='1'}));
    assert.equal(accepted.confirmed,true);
  }
  await check('Buzzer',[...args,'-Enabled','1'],false,['POST','/api/buzzer','enabled=1'],'{"enabled":false}');
  await check('CheckRestore',['-RecoveryDirectory',scratch,'-Run'],false);
  if(process.platform==='win32'){
    const fixture=String.raw`
      $ErrorActionPreference='Stop'
      $root = $env:LAMP_FIXTURE_ROOT
      function Protect-LampSample([string]$name,[byte[]]$bytes) {
        $sealed = [Security.Cryptography.ProtectedData]::Protect($bytes,$null,'CurrentUser')
        [IO.File]::WriteAllBytes((Join-Path $directory "RayanLamp.$name.dpapi"),$sealed)
      }
      foreach ($case in 'match','changed','wrong-hash','short','damaged','other-host','other-md5') {
        $directory = (New-Item -ItemType Directory -Path (Join-Path $root $case)).FullName
        $data = [byte[]]::new(4096)
        $data[0] = 0xE9
        $md5 = [Convert]::ToHexString([Security.Cryptography.MD5]::HashData($data))
        $sha = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($data))
        $target = if ($case -eq 'other-host') { 'lamp.invalid' } else { 'rayanlamp.local' }
        if ($case -eq 'other-md5') { $md5 = '0' * 32 }
        $info = @{product='rayanlamp';size=$data.Length;hash=$md5} | ConvertTo-Json -Compress
        $settings = @{Host=$target;'update/info'=$info;label='synthetic-private'} | ConvertTo-Json -Compress
        Protect-LampSample 'config.json' ([Text.Encoding]::UTF8.GetBytes($settings))
        if ($case -eq 'wrong-hash') { $sha = '0' * 64 }
        Protect-LampSample 'sha256' ([Text.Encoding]::UTF8.GetBytes($sha))
        Protect-LampSample 'sketch' $data
        if ($case -eq 'changed') { $data[1] = 1 }
        $stream = [IO.MemoryStream]::new()
        $zip = [IO.Compression.GZipStream]::new($stream,[IO.Compression.CompressionMode]::Compress,$true)
        try { $zip.Write($data) } finally { $zip.Dispose() }
        $archive = $stream.ToArray()
        $stream.Dispose()
        if ($case -eq 'short') { $archive = $archive[0..17] }
        if ($case -eq 'damaged') { $archive[-8] = $archive[-8] -bxor 1 }
        Protect-LampSample 'restore.bin' $archive
      }
    `;
    const made=await shell(['-Command',fixture],{LAMP_FIXTURE_ROOT:scratch});
    assert.equal(made.code,0);
    for(const name of ['match','changed','wrong-hash','short','damaged','other-host','other-md5']){
      const report=await check('CheckRestore',['-RecoveryDirectory',join(scratch,name)],name==='match');
      if(name==='match'){
        assert.equal(report.full_flash,false);
        assert.equal(report.restore_executed,false);
      }
    }
  }
  console.log('Lamp CLI passed '+assertions+' offline and loopback cases. DPAPI fixtures '+(process.platform==='win32'?'passed.':'skipped on non-Windows.'));
} finally {
  server.close();
  if(dirname(scratch)===root&&/^\.lamp-test-[A-Za-z0-9]{6}$/.test(basename(scratch))){
    await rm(scratch,{recursive:true,force:true});
  }
}
