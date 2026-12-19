from service import *
d=Ndi('SJ-Multiview QA '+secrets.token_hex(3),320,180,30)
lib=d.lib
lib.NDIlib_send_get_source_name.restype=P
lib.NDIlib_recv_create_v3.restype=P
recv=P(lib.NDIlib_recv_create_v3(None))
assert recv
try:
    lib.NDIlib_recv_connect(recv,P(lib.NDIlib_send_get_source_name(d.handle)))
    got=set()
    for i in range(100):
        pixels=np.zeros((180,320,4),np.uint8)
        pixels[:,:,2:]=255
        d.send(pixels,np.zeros((1600,2),np.float32))
        v=Video()
        a=Audio()
        result=lib.NDIlib_recv_capture_v2(recv,C.byref(v),C.byref(a),None,50)
        if result==1:
            assert (v.width,v.height)==(320,180)
            lib.NDIlib_recv_free_video_v2(recv,C.byref(v))
            got.add('video')
        if result==2:
            assert a.channels==2 and a.rate==48000
            lib.NDIlib_recv_free_audio_v2(recv,C.byref(a))
            got.add('audio')
        if len(got)==2:break
        time.sleep(.015)
    print('NDI',got,d.count())
    assert len(got)==2
finally:
    lib.NDIlib_recv_destroy(recv)
    d.close()
