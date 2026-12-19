"""SJ-Multiview 1.2.1 · SunjooAn. Private LAN media worker."""
import asyncio as aio
import base64
import ctypes as C
import io
import ipaddress
import json
import mmap
import os
import secrets
import struct
import sys
import threading
import time
from fractions import Fraction
from pathlib import Path

import av
import numpy as np
import qrcode
from aiohttp import web
from aiortc import (MediaStreamTrack, RTCPeerConnection, RTCConfiguration,
                    RTCSessionDescription, RTCRtpSender)


def report(**fields):
    print(json.dumps(fields), flush=True)


I, P, L = C.c_int, C.c_void_p, C.c_int64


class Sender(C.Structure):
    _fields_ = [('name', C.c_char_p), ('groups', P), ('clock_video', C.c_bool), ('clock_audio', C.c_bool)]


class Video(C.Structure):
    _fields_ = [('width', I), ('height', I), ('fourcc', I), ('n', I), ('d', I),
                ('aspect', C.c_float), ('progressive', I), ('tc', L), ('data', P),
                ('stride', I), ('meta', P), ('stamp', L)]


class Audio(C.Structure):
    _fields_ = [('rate', I), ('channels', I), ('samples', I), ('tc', L),
                ('data', P), ('stride', I), ('meta', P), ('stamp', L)]


class Ndi:
    def __init__(self, name, w, h, fps):
        folder = os.getenv('NDI_RUNTIME_DIR_V6') or r'C:\Program Files\NDI\NDI 6 Runtime\v6'
        self.lib = lib = C.CDLL(str(Path(folder) / 'Processing.NDI.Lib.x64.dll'))
        lib.NDIlib_initialize.restype = C.c_bool
        if not lib.NDIlib_initialize():
            raise RuntimeError('NDI 6 initialization failed')
        lib.NDIlib_send_create.restype = P
        self.handle = P(lib.NDIlib_send_create(C.byref(Sender(name.encode(), None, False, False))))
        if not self.handle:
            raise RuntimeError('NDI sender unavailable')
        self.frame = Video(w, h, int.from_bytes(b'BGRX','little'),fps,1,w/h,1,2**63-1,None,w*4,None,0)

    def count(self):
        return self.lib.NDIlib_send_get_no_connections(self.handle, 0)

    def send(self, pixels, samples):
        self.frame.data = pixels.ctypes.data
        self.lib.NDIlib_send_send_video_v2(self.handle, C.byref(self.frame))
        if samples is not None:
            planar = samples.T.copy()
            a = Audio(48000,2,len(samples),2**63-1,planar.ctypes.data,len(samples)*4,None,0)
            self.lib.NDIlib_send_send_audio_v2(self.handle,C.byref(a))

    def close(self):
        self.lib.NDIlib_send_destroy(self.handle)
        self.lib.NDIlib_destroy()


class Feed(MediaStreamTrack):
    def __init__(self, kind):
        super().__init__()
        self.kind = kind
        self.queue = aio.Queue(3 if kind=='video' else 8)

    async def recv(self):
        return await self.queue.get()

    def push(self, frame):
        if self.queue.full():
            self.queue.get_nowait()
        self.queue.put_nowait(frame)


class Studio:
    def __init__(self, cfg):
        self.cfg = cfg
        self.io_lock = aio.Lock()
        self.w, self.h, self.fps = cfg['width'],cfg['height'],cfg['fps']
        self.offset = 64+self.w*self.h*4
        self.mem = mmap.mmap(-1,self.offset+65536*8,tagname=cfg['tag'])
        self.peers = {}
        self.blocked = set()
        self.pin = f"{secrets.randbelow(1000000):06d}"
        self.failed = {}
        self.token = secrets.token_urlsafe(24)
        self.done = aio.Event()
        self.ndi = self.encoder = None
        self.error = ''
        self.n = self.seq = self.pos = self.samples = 0
        self.bitrate = self.maximum = cfg['mbps']*1000000
        self.codec = '대기'
        self.hardware = True
        self.started = time.monotonic()
        self.force_key = True
        if cfg['ndi']:
            try:
                self.ndi = Ndi(cfg['ndi'], self.w,self.h,self.fps)
            except Exception as ex:
                if not cfg['web']:
                    raise RuntimeError('NDI 6 Runtime 확인 필요') from ex
                self.error = 'NDI 6 Runtime 확인 필요'

    def notify(self,**values):
        report(id=self.cfg.get('id',''),tag=self.cfg['tag'],**values)

    def encode(self, pixels):
        frame = av.VideoFrame.from_ndarray(pixels,format='bgra').reformat(format='yuv420p')
        frame.pts = int((time.monotonic()-self.started)*90000)
        frame.time_base = Fraction(1,90000)
        if self.force_key:
            frame.pict_type = av.video.frame.PictureType.I
            self.force_key = False
        if self.encoder is None:
            for codec in (['h264_nvenc','h264_qsv','h264_amf'] if self.hardware else [])+['libx264']:
                try:
                    enc = av.CodecContext.create(codec,'w')
                    enc.width,enc.height,enc.pix_fmt = self.w,self.h,'yuv420p'
                    enc.time_base,enc.framerate = frame.time_base,Fraction(self.fps,1)
                    enc.gop_size,enc.max_b_frames,enc.bit_rate = self.fps,0,self.bitrate
                    enc.options = {'libx264':{'preset':'ultrafast','tune':'zerolatency','profile':'baseline'},
                                   'h264_nvenc':{'preset':'p2','tune':'ull','zerolatency':'1','profile':'baseline'},
                                   'h264_qsv':{'async_depth':'1','profile':'baseline'},
                                   'h264_amf':{'usage':'ultralowlatency','profile':'baseline'}}[codec]
                    enc.open()
                    self.encoder,self.codec = enc,codec
                    break
                except Exception:
                    if codec=='libx264':
                        raise
        try:
            return self.encoder.encode(frame)
        except Exception:
            if self.codec=='libx264':
                raise
            self.encoder = None
            self.hardware = False
            return self.encode(pixels)

    def produce(self, send_web, send_ndi):
        seq, = struct.unpack_from('<I',self.mem)
        if seq==self.seq or seq&1:
            return [],None
        pixels = np.frombuffer(self.mem,dtype=np.uint8,count=self.w*self.h*4,offset=64).reshape(self.h,self.w,4).copy()
        if struct.unpack_from('<I',self.mem)[0]!=seq:
            return [],None
        self.seq = seq
        samples = None
        if self.cfg['audio']:
            pos = struct.unpack_from('<I',self.mem,8)[0]
            count = min((pos-self.pos)%65536,9600)
            if count:
                ring = np.frombuffer(self.mem,dtype='<f4',offset=self.offset).reshape(-1,2)
                samples = ring[np.arange(pos-count,pos)%65536]
                self.pos = pos
        if send_ndi:
            self.ndi.send(pixels,samples)
        return self.encode(pixels) if send_web else [],samples

    async def pump(self):
        while not self.done.is_set():
            before = time.monotonic()
            active = [p for p in self.peers.values() if p['pc'].connectionState=='connected']
            self.mem[4] = int(bool(active or self.n))
            if not self.mem[4]:
                self.pos = struct.unpack_from('<I',self.mem,8)[0]
                self.encoder = None
                self.codec = '대기'
                await aio.sleep(.1)
                continue
            async with self.io_lock:
                packets,samples = await aio.to_thread(self.produce,bool(active),self.n>0)
            for pkt in packets:
                for p in active:
                    p['video'].push(pkt)
            if samples is not None and active:
                array = np.clip(samples*32767,-32768,32767).astype(np.int16).reshape(1,-1)
                af = av.AudioFrame.from_ndarray(array,format='s16',layout='stereo')
                af.sample_rate,af.time_base,af.pts = 48000,Fraction(1,48000),self.samples
                self.samples += len(samples)
                for p in active:
                    p['audio'].push(af)
            await aio.sleep(max(.001, .48/self.fps-(time.monotonic()-before)))

    async def authorize(self, req):
        ip = req.remote
        if not ip or ip in self.blocked or not ipaddress.ip_address(ip).is_private:
            raise web.HTTPForbidden()
        if req.content_type != "application/json":
            raise web.HTTPUnsupportedMediaType()
        now = time.monotonic()
        attempts = [t for t in self.failed.get(ip, []) if t > now-60]
        if len(attempts)>=5:
            raise web.HTTPTooManyRequests()
        self.failed[ip] = attempts+[now]
        entered = str((await req.json()).get("pin",""))
        if not entered.isascii() or not secrets.compare_digest(entered,self.pin):
            raise web.HTTPUnauthorized()
        self.failed.pop(ip,None)
        return web.json_response({"token":self.token},headers={"Cache-Control":"no-store"})

    async def offer(self, req):
        ip = req.remote
        if not ip or ip in self.blocked or not ipaddress.ip_address(ip).is_private:
            raise web.HTTPForbidden()
        if not secrets.compare_digest(req.headers.get('Authorization',''), 'Bearer '+self.token):
            raise web.HTTPUnauthorized()
        if len(self.peers)>=8:
            raise web.HTTPServiceUnavailable()
        body = await req.json()
        pc = RTCPeerConnection(RTCConfiguration(iceServers=[]))
        ident = secrets.token_hex(8)
        p = self.peers[ident] = dict(ip=ip, pc=pc,video=Feed('video'),audio=Feed('audio'),since=time.monotonic())
        @pc.on('connectionstatechange')
        async def state():
            if pc.connectionState in ('failed','closed'):
                self.peers.pop(ident,None)
                await pc.close()
            if pc.connectionState=='connected':
                self.force_key = True
        try:

            video = pc.addTransceiver('video', direction='sendonly')

            video.setCodecPreferences([c for c in RTCRtpSender.getCapabilities('video').codecs if c.mimeType=='video/H264'])
            await pc.setRemoteDescription(RTCSessionDescription(sdp=body['sdp'],type='offer'))
            pc.addTrack(p['video'])
            if self.cfg['audio']:
                pc.addTrack(p['audio'])
            await pc.setLocalDescription(await pc.createAnswer())
            return web.json_response(dict(sdp=pc.localDescription.sdp,type='answer',cells=self.cfg['cells'],
                                          width=self.w,height=self.h))
        except Exception:
            self.peers.pop(ident,None)
            await pc.close()
            raise web.HTTPBadRequest()

    async def status(self):
        tick = 0
        while not self.done.is_set():
            self.n = self.ndi.count() if self.ndi else 0
            clients = []
            worst = 0
            for p in list(self.peers.values()):
                pc = p['pc']
                if p['ip'] in self.blocked or (pc.connectionState!='connected' and time.monotonic()-p['since']>20):
                    await pc.close()
                    continue
                loss = delay = 0
                for s in (await pc.getStats()).values():
                    if s.type=='remote-inbound-rtp' and s.kind=='video':
                        loss = (s.fractionLost or 0)*100/256
                        delay = int((s.roundTripTime or 0)*1000)
                worst = max(worst,loss)
                clients.append(f"{p['ip']}   {pc.connectionState}   RTT {delay} ms   손실 {loss:.1f}%")
            if self.cfg['auto'] and clients and tick%6==5:
                rate = max(750000,int(self.bitrate*.75)) if worst>4 else min(self.maximum,self.bitrate+250000) if worst<1 else self.bitrate
                if rate!=self.bitrate:
                    self.bitrate = rate
                    self.encoder = None
                    self.force_key = True
            tick += 1
            self.notify(status=f"{self.error} NDI {self.n}대 · WebRTC {len(clients)}대 · {self.codec} · 목표 {self.bitrate/1e6:g} Mbps", clients=clients)
            await aio.sleep(1)

    async def run(self):
        loop = aio.get_running_loop()
        def commands():
            for line in sys.stdin.buffer:
                if line.startswith(b'block '):
                    loop.call_soon_threadsafe(self.blocked.add,line.split()[1].decode())
                else:
                    break
            loop.call_soon_threadsafe(self.done.set)
        threading.Thread(target=commands,daemon=True).start()
        if self.cfg['web']:
            app = web.Application(client_max_size=65536)
            async def page(req):
                return web.FileResponse(Path(__file__).with_name('viewer.html'),headers={'Cache-Control':'no-store','Referrer-Policy':'no-referrer'})
            app.router.add_get('/',page)
            app.router.add_post('/offer',self.offer)
            app.router.add_post("/pin",self.authorize)
            runner = web.AppRunner(app,access_log=None)
            await runner.setup()
            host,port = self.cfg['host'],self.cfg['port']
            await web.TCPSite(runner,host,port).start()
            link = f'http://{host}:{port}/#{self.token}'
            buf = io.BytesIO()
            qrcode.make(link).save(buf,format='PNG')
            report(link=link,pin=self.pin,qr=base64.b64encode(buf.getvalue()).decode())
        jobs = [aio.create_task(job()) for job in (self.pump,self.status,self.done.wait)]
        finished,_ = await aio.wait(jobs,return_when=aio.FIRST_COMPLETED)
        self.done.set()
        self.mem[4] = 0
        await aio.gather(*jobs)
        if self.cfg['web']:
            await runner.cleanup()
        for p in list(self.peers.values()):
            await p['pc'].close()
        if self.ndi:
            self.ndi.close()
        self.mem.close()


# SJ-Multiview v1.2.1 · SunjooAn
import html
import contextlib

class Hub:
    def __init__(self):
        self.channels = {}
        self.runner = None
        self.address = None
        self.directory = False

    async def route(self, req):
        path = req.match_info.get('path','').strip('/')
        if not path:
            if self.directory:
                links = ''.join(f'<p><a href="/{k}/">{html.escape(s.cfg["name"])}</a></p>'
                                for k,s in self.channels.items() if s.cfg['web'])
                return web.Response(content_type='text/html',text='<meta charset=utf-8><title>SJ-Multiview</title>'
                    '<body style="background:#161a22;color:white;font:24px sans-serif;padding:6%"><style>a{color:#87caff}</style>'
                    'SJ-Multiview · SunjooAn v1.2.1'+links,headers={'Cache-Control':'no-store'})
            raise web.HTTPFound('/camera/')
        key,_,action=path.partition('/')
        s=self.channels.get(key)
        if not s or not s.cfg['web']:
            raise web.HTTPNotFound()
        if not action and req.method=='GET':
            return web.FileResponse(Path(__file__).with_name('viewer.html'),headers={'Cache-Control':'no-store','Referrer-Policy':'no-referrer'})
        if req.method=='POST':
            if action=='pin': return await s.authorize(req)
            if action=='offer': return await s.offer(req)
        raise web.HTTPNotFound()

    async def close_web(self,s):
        s.cfg['web']=False
        for item in list(s.peers.values()):
            await item['pc'].close()
        s.peers.clear()
        if self.runner and not any(c.cfg['web'] for c in self.channels.values()):
            await self.runner.cleanup()
            self.runner=self.address=None

    async def enable_web(self,s):
        cfg=s.cfg
        addr=cfg['host'],cfg['port']
        if self.runner and self.address!=addr:
            raise ValueError('기존 채널과 같은 IP 및 포트를 선택하세요')
        if not self.runner:
            app=web.Application(client_max_size=65536)
            app.router.add_route('*','/{path:.*}',self.route)
            runner=web.AppRunner(app,access_log=None)
            await runner.setup()
            try:
                await web.TCPSite(runner,*addr).start()
            except Exception:
                await runner.cleanup()
                raise
            self.runner,self.address=runner,addr
        cfg['web']=True
        s.token=secrets.token_urlsafe(24)
        s.pin=f'{secrets.randbelow(1000000):06d}'
        while any(t is not s and t.pin==s.pin for t in self.channels.values()):
            s.pin=f'{secrets.randbelow(1000000):06d}'
        link=f'http://{addr[0]}:{addr[1]}/{cfg["id"]}/#{s.token}'
        buf=io.BytesIO()
        qrcode.make(link).save(buf,format='PNG')
        s.notify(link=link,pin=s.pin,qr=base64.b64encode(buf.getvalue()).decode())

    async def remove(self,key):
        s=self.channels.pop(key,None)
        if not s:return
        s.done.set()
        await self.close_web(s)
        await aio.gather(*s.jobs,return_exceptions=True)
        if s.ndi:s.ndi.close()
        s.mem.close()

    async def change(self,msg):
        key=msg['id']
        if key not in ('pd','camera','ch3','ch4'):return
        cmd=msg.get('cmd','start')
        s=self.channels.get(key)
        if cmd=='stop':
            await self.remove(key)
            return
        if cmd=='block':
            if s:s.blocked.add(msg['ip'])
            return
        self.directory=msg.get('directory',self.directory)
        if cmd=='start':
            await self.remove(key)
            cfg=dict(msg,web=False,ndi='')
            s=self.channels[key]=Studio(cfg)
            s.jobs=[aio.create_task(s.pump()),aio.create_task(s.status())]
            def failure(job):
                if not job.cancelled() and job.exception() and self.channels.get(key) is s:
                    s.notify(fault=str(job.exception()))
                    aio.create_task(self.remove(key))
            for task in s.jobs:task.add_done_callback(failure)
        if not s:return
        errors=[]
        if msg['web'] and not s.cfg['web']:
            try:await self.enable_web(s)
            except Exception as e:errors.append('WebRTC '+str(e))
        elif not msg['web'] and s.cfg['web']:
            await self.close_web(s)
        if msg['ndi'] and not s.ndi:
            try:s.ndi=Ndi(msg['ndi'],s.w,s.h,s.fps)
            except Exception:errors.append('NDI 6 Runtime / 이름 확인')
        elif not msg['ndi'] and s.ndi:
            async with s.io_lock:
                s.n=0
                s.ndi.close()
                s.ndi=None
        s.error=' · '.join(errors)
        s.notify(web=s.cfg['web'],ndi=bool(s.ndi),status=s.error or '송출 준비 완료')

    async def run(self):
        while True:
            line=await aio.to_thread(sys.stdin.buffer.readline)
            if not line or line.strip()==b'stop':break
            msg=json.loads(line)
            try:await self.change(msg)
            except Exception as e:report(id=msg['id'],fault=str(e))
        for key in list(self.channels):await self.remove(key)


if __name__=='__main__':
    if '--hub' in sys.argv:
        aio.run(Hub().run())
        sys.exit(0)
    aio.run(Studio(json.loads(sys.stdin.buffer.readline())).run())



