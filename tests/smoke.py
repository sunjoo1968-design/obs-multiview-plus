import asyncio as a, sys, json, os, struct, mmap, uuid, pathlib
from aiohttp import ClientSession
from aiortc import RTCPeerConnection, RTCConfiguration, RTCSessionDescription

async def run():
    tag='Local\\Test'+uuid.uuid4().hex
    portrait=len(sys.argv)>1
    w,h=(720,1280) if portrait else (640,360)
    n=w*h*4
    buf=mmap.mmap(-1,64+n+65536*8,tagname=tag)
    cfg=dict(width=w,height=h,fps=30,mbps=2,host='127.0.0.1',port=20000+uuid.uuid4().int%20000,tag=tag,web=True,ndi='SJ-MV-QA' if portrait else '',audio=not portrait,cells=[[0,0,w,h]],auto=True)
    p=await a.create_subprocess_exec(sys.executable,'-B','service.py',stdin=-1,stdout=-1)
    p.stdin.write(json.dumps(cfg).encode()+b'\n')
    pc=RTCPeerConnection(RTCConfiguration(iceServers=[]))
    try:
        msg=json.loads(await a.wait_for(p.stdout.readline(),15))
        url,token=msg['link'].split('#')
        async with ClientSession() as s:
            assert (await s.get(url)).status==200
            assert (await s.post(url+'offer')).status==401
            assert (await s.post(url+"pin",json={"pin":"bad"})).status==401
            assert (await (await s.post(url+"pin",json={"pin":msg["pin"]})).json())["token"]==token
            print("auth OK",flush=True)
            for kind in ['video','audio']:pc.addTransceiver(kind,direction='recvonly')
            await pc.setLocalDescription(await pc.createOffer())
            res=await s.post(url+'offer',json={'sdp':pc.localDescription.sdp},headers={'Authorization':'Bearer '+token})
            answer=await res.json()
            await pc.setRemoteDescription(RTCSessionDescription(sdp=answer['sdp'],type='answer'))
            frames=[a.create_task(t.receiver.track.recv()) for t in pc.getTransceivers() if not portrait or t.kind=="video"]
            buf[64:64+n]=bytes([0,0,255,255])*(w*h)
            for i in range(360):
                struct.pack_into('<I',buf,0,2*(i+1))
                struct.pack_into('<I',buf,8,1600*i%65536)
                await a.sleep(.033)
                if all(f.done() for f in frames):break
            assert all(f.done() for f in frames),pc.connectionState
            v=frames[0].result()
            assert (v.width,v.height)==(w,h)
            assert v.to_ndarray(format='rgb24')[50,50,0]>200
            print('H264',v.width,v.height,'audio',0 if portrait else frames[1].result().sample_rate,flush=True)
            p.stdin.write(b'block 127.0.0.1\n')
            await a.sleep(1.5)
            assert (await s.post(url+'offer')).status==403
            print('block OK')
    finally:
        await pc.close()
        p.stdin.write(b'stop\n')
        p.stdin.close()
        await a.wait_for(p.wait(),10)
        buf.close()
    assert p.returncode==0
a.run(run())



