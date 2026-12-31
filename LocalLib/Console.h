#pragma once

// Same-origin browser client. JavaScript never needs to hold a bearer token.
static const char consolePage[] PROGMEM = R"HTML(<!doctype html>
<html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>PU850 · Live readings</title>
<style>
:root{color-scheme:light dark;--bg:#edf2f6;--panel:#fff;--ink:#172b44;--sub:#4c6275;--line:#c2d0db;--accent:#086556;--contrast:white}
@media(prefers-color-scheme:dark){:root{--bg:#0e1925;--panel:#162638;--ink:#f2f7fc;--sub:#bbccde;--line:#445e72;--accent:#85e0cc;--contrast:#102632}}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--ink);font:1rem/1.5 system-ui,sans-serif}
main{width:min(28rem,100%);margin:clamp(2rem,14vh,9rem) auto;padding:1rem}
article{background:var(--panel);padding:clamp(1rem,5vw,2rem);border-radius:1rem;border:1px solid var(--line)}
header{display:flex;align-items:center;gap:.7rem;letter-spacing:.1em;font-size:.86rem;font-weight:700;color:var(--accent)}
svg{width:2rem;height:2rem;stroke:currentColor;fill:none;stroke-width:2}
h1{font-size:1.75rem;margin:.75rem 0 0;letter-spacing:-.03em}
p{margin:.25rem 0 1.25rem;color:var(--sub)}
button,input,output{font:inherit;padding:.75rem .9rem;border-radius:.5rem;border:1px solid var(--line);display:block;width:100%;margin:.35rem 0 1rem}
input,output{background:var(--bg);color:var(--ink)}
button{cursor:pointer;font-weight:600;background:var(--accent);border-color:transparent;color:var(--contrast);margin-bottom:0}
button:disabled{opacity:.6;cursor:wait}
#end{background:none;color:var(--ink);border-color:var(--line)}
:focus-visible{outline:3px solid var(--accent);outline-offset:3px}
output{font:1.3rem/1.5 ui-monospace,monospace;overflow-wrap:anywhere;min-height:4rem}
</style>
<main><article>
<header><svg viewBox="0 0 32 32" aria-hidden="true"><rect x="2" y="5" width="28" height="22" rx="4"/><path d="M5 17h5l3-7 5 12 3-7h6"/></svg>PU850</header>
<h1>Live readings</h1>
<p role="status" id="notice">Checking connection…</p>
<form id="login" method="post" action="/login" hidden>
<label for="pass">Indicator password</label>
<input id="pass" type="password" maxlength="15" autocomplete="current-password" required>
<button id="submit">Sign in</button>
</form>
<section id="live" hidden>
<label for="value">Latest device message</label>
<output id="value">Waiting for data…</output>
<button id="read">Request weight</button>
<button id="end">Sign out</button>
</section>
</article></main>
<script>
'use strict';
const byId=id=>document.getElementById(id);
const form=byId('login'),live=byId('live'),pass=byId('pass'),notice=byId('notice');
let socket;
function signedOut(message){
  if(socket){socket.onclose=null;socket.close();socket=null}
  byId('value').textContent='Waiting for data…';
  pass.value='';live.hidden=true;form.hidden=false;notice.textContent=message;
}
function connect(){
  form.hidden=true;live.hidden=false;notice.textContent='Connecting…';
  byId('read').disabled=true;
  const current=new WebSocket('ws://'+location.host+'/ws');
  socket=current;
  current.onopen=()=>{
    if(socket!==current)return;
    notice.textContent='Connected';byId('read').disabled=false;
    current.send('client:helloWorld');
  };
  current.onmessage=event=>{
    if(socket===current&&typeof event.data==='string')byId('value').textContent=event.data;
  };
  current.onclose=event=>{
    if(socket!==current)return;
    if(event.code===1008)return signedOut('Session ended. Sign in again.');
    notice.textContent='Connection lost. Reconnecting…';byId('read').disabled=true;
    setTimeout(()=>{if(socket===current)resume()},2500);
  };
}
async function resume(){
  const previous=socket;
  try{
    const reply=await fetch('/auth',{cache:'no-store'});
    if(previous!==socket)return;
    if(reply.ok)return connect();
    signedOut(reply.status===401?'Sign in to connect.':'Indicator busy. Try again shortly.');
  }catch{if(previous===socket)signedOut('Device unavailable. Check your connection.')}
}
form.onsubmit=async event=>{
  event.preventDefault();
  if(new TextEncoder().encode(pass.value).length>15){
    notice.textContent='Use a password of up to 15 bytes.';return;
  }
  byId('submit').disabled=true;notice.textContent='Signing in…';
  const body=new URLSearchParams({password:pass.value});pass.value='';
  try{
    const reply=await fetch('/login',{method:'POST',headers:{'X-PU-Session':'cookie'},body});
    if(reply.ok)return connect();
    const errors={400:'Check the password format.',401:'Incorrect password.',403:'Access denied.',429:'Try again in one minute.'};
    signedOut(errors[reply.status]||'Indicator busy. Try again shortly.');
  }catch{signedOut('Device unavailable. Check your connection.')}
  finally{byId('submit').disabled=false}
};
byId('read').onclick=()=>{if(socket?.readyState===WebSocket.OPEN)socket.send('weight')};
byId('end').onclick=async()=>{
  byId('end').disabled=true;
  try{
    const reply=await fetch('/logout',{method:'POST'});
    if(reply.ok||reply.status===401)signedOut('Signed out.');
    else notice.textContent='Could not sign out. Try again.';
  }catch{notice.textContent='Could not sign out. Check your connection.'}
  finally{byId('end').disabled=false}
};
resume();
</script></html>)HTML";

static void registerConsole(AsyncWebServer *server) {
	server->on(AsyncURIMatcher::exact("/console"), HTTP_GET, [](AsyncWebServerRequest *request) {
		auto *response = request->beginResponse(
			200, "text/html; charset=utf-8",
			reinterpret_cast<const uint8_t *>(consolePage), sizeof(consolePage) - 1);
		response->addHeader("X-Frame-Options", "DENY");
		response->addHeader("Referrer-Policy", "no-referrer");
		response->addHeader("Content-Security-Policy",
			"default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
			"connect-src 'self' ws:; frame-ancestors 'none'; form-action 'self'; base-uri 'none'");
		request->send(response);
	});
}
