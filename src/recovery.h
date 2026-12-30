#pragma once

// Compiled into both firmware slots. No dependency on LittleFS, DNS or external scripts.
constexpr char repairPage[] = R"HTML(<!doctype html>
<html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>PandaGarage recovery</title>
<style>body{max-width:34rem;margin:10vh auto;padding:1rem;font:1rem/1.5 system-ui;color:#17283a}
label,input,button{display:block;margin:.7rem 0}input,button{padding:.65rem;font:inherit;max-width:90%}
button{color:white;background:#075985;border:0;border-radius:.35rem}output{display:block;margin:1rem 0}</style>
<h1>PandaGarage recovery</h1>
<form id="restore" hidden>
<p>Choose the HW-2 firmware update (.bin). It includes the WebUI. Keep the door stationary.</p>
<label>Admin password, if enabled <input type="password" id="admin" autocomplete="current-password"></label>
<input type="file" id="image" required accept=".bin"><button>Restore firmware</button></form>
<form id="setup" hidden>
<p>Connect to Wi-Fi first. After restart open /recovery on the device's network address to restore the WebUI.</p>
<label>Network name<input name="ssid" required maxlength="32"></label>
<label>Wi-Fi password<input name="pwd" type="password" maxlength="63"></label>
<button>Test network and save</button></form>
<output id="result" role="status"></output>
<script>
const byId=id=>document.getElementById(id);
const result=byId('result'), form=byId(location.pathname.startsWith('/captive')?'setup':'restore');
form.hidden=false;
async function post(path,body,headers={}) {
 const r=await fetch('/api/'+path,{method:'POST',body,headers});
 if(!r.ok) throw Error('Request failed ('+r.status+'). Check your settings and try again.');
 return r;
}
form.onsubmit=async e=>{
 e.preventDefault();
 const button=form.querySelector('button');
 button.disabled=true;
 try {
  if(form.id==='restore'){
   const f=byId('image').files[0];
   if(f.size<=2048||f.size>0x370000)throw Error('Select a firmware update image.');
   const headers={}, pwd=byId('admin').value;
   if(pwd)headers.Authorization=(await (await post('auth',new URLSearchParams({pwd,session:"temporary"}))).json()).token;
   const body=new FormData();body.append('file',f);
   result.textContent='Restoring. Keep power connected.';
   await post('ota/fw',body,headers);
   result.textContent='Restarting. Open the dashboard once the device reconnects.';
  } else {
   result.textContent='Checking network…';
   await post('setup/2',new URLSearchParams(new FormData(form)));
   const test=await fetch('/api/network-test');
   if(!(await test.text()).includes('"connected"'))throw Error('Connection failed.');
   const info=await (await fetch('/api/setup/3')).json();
   await post('setup/4',null);
   result.textContent='Restarting. Open http://'+info.ip+'/recovery. Admin password: '+info.pwd;
  }
 }catch(err){result.textContent=err.message;button.disabled=false;}
};
</script></html>)HTML";
