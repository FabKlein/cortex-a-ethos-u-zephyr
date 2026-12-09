#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Explicit board test: requires the USB image and prepared NASA reference."""
import sys, argparse, contextlib, zlib
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import usb_video as u

args=argparse.Namespace(vid=0x2fe3,pid=9,serial=None,libusb=None,timeout=10)
@contextlib.contextmanager
def session():
    dev,bridge=u.open_device(args)
    try:
        bridge.hello()
        yield dev,bridge
    finally:
        u.close_device(dev)

def send(dev,h,payload=b''):
    import time
    deadline=time.monotonic()+10
    u.write_exact(dev,1,h.encode(),deadline)
    u.write_exact(dev,1,payload,deadline)
    return deadline

def read_reply(dev,deadline):
    h=u.Header.decode(u.read_exact(dev,0x81,32,deadline))
    b=u.read_exact(dev,0x81,h.length,deadline)
    assert zlib.crc32(b)==h.crc
    return h,b

def echo():
    with session() as (dev,bridge):
        payload=bytes(range(256))*64
        h,b=bridge.exchange(u.Header(u.ECHO,7,length=len(payload)),payload,u.ECHO_REPLY)
        assert b==payload

def main():
    raw=(Path(__file__).resolve().parents[1] / '.cache/usb-video/faces-10s.rgb565').read_bytes()[:u.INPUT_BYTES]
    for attempt in range(3): echo()
    print('PASS repeated configure/deconfigure',flush=True)
    with session() as (dev,bridge):
        h,_=read_reply(dev,send(dev,u.Header(u.FRAME,1,640,480,1280,len(raw),crc=zlib.crc32(raw)^1),raw))
        assert h.kind==u.ERROR
        bridge.hello()
        h,_=bridge.exchange(u.Header(u.ECHO,1,length=3),b'abc',u.ECHO_REPLY)
    print('PASS bad frame CRC rejected; HELLO recovers',flush=True)
    with session() as (dev,bridge):
        h,_=read_reply(dev,send(dev,u.Header(u.FRAME,2,640,480,1280,len(raw),crc=zlib.crc32(raw)),raw))
        assert h.kind==u.ERROR
    print('PASS wrong sequence rejected',flush=True)
    with session() as (dev,bridge):
        h,_=read_reply(dev,send(dev,u.Header(u.FRAME,1,640,480,1280,0x100000)))
        assert h.kind==u.ERROR
    echo()
    print('PASS oversized header rejected; reconfigure recovers',flush=True)
    with session() as (dev,bridge):
        import time
        u.write_exact(dev,1,u.Header(u.FRAME,1,640,480,1280,len(raw)).encode()[:8],time.monotonic()+10)
    echo()
    print('PASS incomplete header cancellation',flush=True)
    with session() as (dev,bridge):
        send(dev,u.Header(u.FRAME,1,640,480,1280,len(raw),crc=zlib.crc32(raw)),raw[:8192])
    echo()
    print('PASS incomplete frame cancellation',flush=True)
    with session() as (dev,bridge):
        deadline=send(dev,u.Header(u.FRAME,1,640,480,1280,len(raw),crc=zlib.crc32(raw)),raw)
        h=u.Header.decode(u.read_exact(dev,0x81,32,deadline))
        assert h.kind==u.RESULT and h.sequence==1
        # Leave the panel body unread so deconfigure cancels a pending IN transfer.
    echo()
    print('PASS pending output cancellation',flush=True)
    with session() as (dev,bridge):
        h,panel=bridge.exchange(u.Header(u.FRAME,1,640,480,1280,len(raw)),raw,u.RESULT)
        assert h.flags==1 and len(panel)==u.OUTPUT_BYTES
        bridge.exchange(u.Header(u.EOS,1),expected=u.ACK)
    print('PASS complete frame after all error/reconnect scenarios',flush=True)


if __name__ == "__main__":
    main()
