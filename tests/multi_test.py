# SunjooAn · SJ-Multiview v1.2.1 · loopback synthetic test
import asyncio as a, sys, json, mmap, uuid, struct
from aiohttp import ClientSession
from aiortc import RTCPeerConnection,RTCConfiguration,RTCSessionDescription

async def test():
    p=await a.create_subprocess_exec(sys.executable,'-B','service.py','--hub',stdin=-1,stdout=-1)
    keys=['pd','camera','ch3','ch4']
    data={}; peers=[]; memory=[]
    port=21000+uuid.uuid4().int%17000
    def send(**m):p.stdin.write(json.dumps(m).encode()+b'\n')
    async def read(key,field):
        while True:
            row=json.loads(await a.wait_for(p.stdout.readline(),12))
            if 'fault' in row:raise RuntimeError(row)
            if row['id']==key and field in row:return row
    try:
        async with ClientSession() as session:
            for i,key in enumerate(keys):
                tag='Local\\mvtest'+uuid.uuid4().hex
                w,h=(640,360) if i%2==0 else (360,640)
                n=w*h*4
                b=mmap.mmap(-1,64+n+65536*8,tagname=tag)
                b[64:64+n]=bytes([0,0,255,255] if not i else [255,0,0,255])*(w*h)
                memory.append(b)
                send(id=key,tag=tag,name=key,width=w,height=h,fps=30,mbps=2,host='127.0.0.1',port=port,
                    web=True,ndi='SJ-MV-QA-'+key if i<2 else '',audio=False,auto=True,cells=[[0,0,w,h]],directory=True)
                r=await read(key,'link')
                url,token=r['link'].split('#')
                assert url.endswith('/'+key+'/')
                data[key]=url,token,r['pin']
                flags=await read(key,'web')
                assert flags['web'] and (i>=2 or flags['ndi']),flags
            assert len({x[2] for x in data.values()})==4
            assert '/pd/' in await (await session.get(f'http://127.0.0.1:{port}/')).text()
            frames=[]
            for key in keys[:2]:
                url,token,pin=data[key]
                assert (await session.post(url+'offer',headers={'Authorization':'Bearer '+data['ch3'][1]})).status==401
                assert (await session.post(url+'pin',json={'pin':data['ch3'][2]})).status==401
                assert (await session.post(url+'pin',json={'pin':pin})).status==200
                pc=RTCPeerConnection(RTCConfiguration(iceServers=[]));peers.append(pc)
                for k in ['video','audio']:pc.addTransceiver(k,direction='recvonly')
                await pc.setLocalDescription(await pc.createOffer())
                res=await session.post(url+'offer',json={'sdp':pc.localDescription.sdp},headers={'Authorization':'Bearer '+token})
                answer=await res.json()
                await pc.setRemoteDescription(RTCSessionDescription(sdp=answer['sdp'],type='answer'))
                frames.append(a.create_task(pc.getTransceivers()[0].receiver.track.recv()))
            for i in range(330):
                for b in memory:struct.pack_into('<I',b,0,2*i+2)
                await a.sleep(.035)
                if all(f.done() for f in frames):break
            for i,t in enumerate(frames):
                v=t.result()
                print(v.width,v.height)
                assert v.to_ndarray(format='rgb24')[30,30,i*2]>200
            send(id='pd',cmd='change',web=False,ndi='SJ-MV-QA-pd')
            assert not (await read('pd','web'))['web']
            assert (await session.get(data['pd'][0])).status==404
            assert (await session.get(data['camera'][0])).status==200
            assert peers[1].connectionState=='connected'
            print('PASS separate 4 PINs, tokens, directory, two media feeds, independent stop')
    finally:
        for pc in peers:await pc.close()
        p.stdin.write(b'stop\n');p.stdin.close()
        await a.wait_for(p.wait(),15)
        for b in memory:b.close()
        assert not p.returncode
a.run(test())
