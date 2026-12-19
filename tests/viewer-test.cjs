const fs=require("node:fs"),vm=require("node:vm"),assert=require("node:assert/strict");
const script=fs.readFileSync(process.argv[2]||__dirname+"/../wireless/viewer.html","utf8").split("<script>")[1].split("</script>")[0];
const token="v".repeat(32);
async function test(hash,deny=false,status=200){
 const ui={},timers=[],loc={hash,pathname:"/"};
 const get=k=>ui[k]??={style:{}};
 const video=get("video");
 let frame,attempt=0;
 Object.assign(video,{paused:true,readyState:0,videoWidth:0,
 requestVideoFrameCallback(cb){frame=cb;return 1},cancelVideoFrameCallback(){frame=null},
 async play(){if(deny&&!attempt++){throw Object.assign(Error(),{name:'NotAllowedError'})}video.paused=false}});
 class PC{
  iceGatheringState="complete";
  addTransceiver(){}close(){}async createOffer(){}async setLocalDescription(){}
  async setRemoteDescription(){
   this.ontrack({track:{kind:"video"}});this.connectionState="connected";this.onconnectionstatechange();
  }
 }
 const ctx={document:{querySelector:get},location:loc,window:{RTCPeerConnection:PC},RTCPeerConnection:PC,navigator:{},innerWidth:360,innerHeight:640,
 MediaStream:class{addTrack(t){this.t=t}getVideoTracks(){return [this.t]}},
 history:{replaceState(a,b,h){loc.hash=h.startsWith("#")?h:""}},prompt:()=>"123456",
 fetch:async(path,req)=>{if(path==="/pin")return {ok:true,json:async()=>({token})};
 assert.equal(req.headers.Authorization,"Bearer "+token);return {status,ok:status===200,json:async()=>({width:1920,height:1080})}},
 clearTimeout(obj){if(obj)obj.cancel=true},setTimeout(cb,delay){let o={cb,delay};timers.push(o);return o}};
 vm.runInNewContext(script,ctx);await new Promise(setImmediate);
 if(status===401){assert.match(get("#message").textContent,/만료/);return}
 if(hash==="#short"){assert.match(get("#message").textContent,/잘렸/);return}
 assert.equal(get("#notice").hidden,false);
 if(deny){assert.match(get("#message").textContent,/제한/);assert.equal(get("#play").hidden,false);get("#play").onclick()}
 else {timers.filter(t=>t.delay===7000&&!t.cancel).forEach(t=>t.cb());assert.match(get("#message").textContent,/도착하지/)}
 video.videoWidth=1920;video.readyState=4;frame();assert.equal(get("#notice").hidden,true);
 video.paused=true;video.onpause();assert.equal(get("#notice").hidden,false);
}
(async()=>{await test("#"+token,true);await test("#"+token);await test("");await test("#short");await test("#"+token,false,401);console.log("PASS QR blocked autoplay, manual resume, first-frame timeout, PIN, truncated QR, expired QR, pause")})();
