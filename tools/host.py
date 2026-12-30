#!/usr/bin/env python3
"""Plays Android for vindu-run, in WSL: shows its pictures into files and touches it (core/nt/link.cpp).

    python3 host.py <frames folder> <script> <command of vindu-run>...

The command gets "--host 3". The script: words "<seconds>:tap:x,y", ":drag:x,y,x,y", ":type:text", ":key:number", ":keyboard:height", ":back", ":shot:name", ":size:w,h,dpi", ":end".
"""
import array, hashlib, hmac, mmap, os, select, socket, struct, subprocess, sys, threading, time, wave

out, script, cmd = sys.argv[1], sys.argv[2].split(), sys.argv[3:]
ours, theirs = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
ours = socket.socket(fileno=os.dup2(ours.detach(), 20, False))  # (the two were 3 and 4)
os.dup2(theirs.fileno(), 3)
os.set_inheritable(3, True)
p = subprocess.Popen(cmd, pass_fds=(3,))
theirs.close()
os.close(3)
begin, todo = time.time(), []


def say(kind, id=0, x=0, y=0):
    ours.send(struct.pack("<IIiiII", kind, id, x, y, int((time.time() - begin) * 1000), 0))


for w in script:
    t, what, *a = w.split(":")
    t, text = float(t), a[0] if a else ""
    a = text.split(",") if text else []
    if what == "tap":
        x, y = map(int, a)
        todo += [(t, lambda x=x, y=y: say(1, 0, x, y)), (t + 0.08, lambda x=x, y=y: say(3, 0, x, y))]
    elif what == "drag":
        x, y, u, v = map(int, a)
        todo.append((t, lambda x=x, y=y: say(1, 0, x, y)))
        for i in range(1, 16):
            todo.append((t + i * 0.016, lambda i=i, x=x, y=y, u=u, v=v: say(2, 0, x + (u - x) * i // 15, y + (v - y) * i // 15)))
        todo.append((t + 0.26, lambda u=u, v=v: say(3, 0, u, v)))
    elif what == "type":  # (a _ is a space)
        for i, c in enumerate(text):
            todo.append((t + i * 0.05, lambda c=c: say(6, ord(" " if c == "_" else c))))
    elif what == "paste":  # all letters at once, as a keyboard gives a word that a finger has drawn
        for c in text:
            todo.append((t, lambda c=c: say(6, ord(" " if c == "_" else c))))
    elif what == "key":  # Windows' number of it
        todo += [(t, lambda a=a: say(4, int(a[0]))), (t + 0.05, lambda a=a: say(5, int(a[0])))]
    elif what == "keyboard":  # so many points of the picture are under one
        todo.append((t, lambda a=a: say(11, 0, 0, int(a[0]))))
    elif what in ("pause", "resume"):
        todo.append((t, lambda k=9 if what == "pause" else 10: say(k)))
    elif what == "net":  # the network is another: 4 there is one, 1 it costs money, 2 it is a mobile one
        todo.append((t, lambda a=a: say(12, int(a[0]))))
    elif what == "back":
        todo.append((t, lambda: say(8)))
    elif what == "size":
        todo.append((t, lambda a=a: say(7, int(a[2]), int(a[0]), int(a[1]))))
    elif what == "noseal":
        pass
    elif what == "shot":
        todo.append((t, lambda a=a: save(a[0])))
    elif what == "end":
        todo.append((t, lambda: count and p.kill()))  # (without a picture it goes on to its --dump)
todo.sort(key=lambda x: x[0])
memory, size, last, count = None, None, None, 0


def save(name):
    if last is None:
        return
    w, h, stride = size
    d = memory[last * stride * h:(last + 1) * stride * h]
    with open(os.path.join(out, name + ".bmp"), "wb") as f:
        f.write(b"BM" + struct.pack("<IIIIiiHHIIIIII", 54 + len(d), 0, 54, 40, w, -h, 1, 32, 0, len(d), 0, 0, 0, 0) + d)


heard, sound, gaps = bytearray(), None, 0


def listen():
    """Plays 10 ms at a time, as a phone does, into <frames folder>/sound.wav."""
    global gaps
    room, due = struct.unpack_from("<I", sound, 4)[0], time.time()
    struct.pack_into("<I", sound, 16, 960)  # the latency of an ordinary phone, 20 ms
    while p.poll() is None:
        due = max(due + 0.01, time.time() - 0.1)
        time.sleep(max(0, due - time.time()))
        written, read = struct.unpack_from("<II", sound, 8)
        have = (written - read) & 0xFFFFFFFF
        if not playing:
            continue
        n = min(have, 480)
        if n < 480 and heard:
            gaps += 1
        for i in range(n):
            at = 4096 + (read + i) % room * 4
            heard.extend(sound[at:at + 4])
        heard.extend(bytes((480 - n) * 4))
        struct.pack_into("<I", sound, 12, (read + n) & 0xFFFFFFFF)


def answer(number, protocol, name):
    try:
        got = [x[4][0] for x in socket.getaddrinfo(name, None, socket.AF_INET6 if protocol == 6 else socket.AF_INET, socket.SOCK_STREAM)]
    except OSError:
        got = []
    b = b"".join(socket.inet_pton(socket.AF_INET6 if protocol == 6 else socket.AF_INET, x.split("%")[0]).ljust(16, b"\0") for x in got[:64])
    ours.send(struct.pack("<IIiiII", 101, number, len(b) // 16, 0, 0, 0) + b)


SEAL = "noseal" not in " ".join(script)  # (a phone whose key store fails)


def keep(number, seal, b):  # in the place of runtime/Keep.java: not for real secrets, but the passwords are not to be read in the file and a changed file is refused
    key, done = b"host.py", None
    stream = lambda n, size: b"".join(hashlib.sha256(key + n + struct.pack("<I", i)).digest() for i in range(size // 32 + 1))
    if SEAL and seal:
        n = os.urandom(16)
        x = n + bytes(p ^ q for p, q in zip(b, stream(n, len(b))))
        done = x + hmac.new(key, x, "sha256").digest()
    elif SEAL and hmac.compare_digest(hmac.new(key, b[:-32], "sha256").digest(), b[-32:]):
        done = bytes(p ^ q for p, q in zip(b[16:-32], stream(b[:16], len(b) - 48)))
    ours.send(struct.pack("<IIiiII", 102, number, done is not None, len(done or b""), 0, 0) + (done or b""))


playing = False
while p.poll() is None:
    while todo and todo[0][0] <= time.time() - begin:
        todo.pop(0)[1]()
    if not select.select([ours], [], [], min(0.05, max(0, todo[0][0] - time.time() + begin)) if todo else 0.05)[0]:
        continue
    fds = array.array("i")
    try:
        data, extra, _, _ = ours.recvmsg(65536 + 20, socket.CMSG_LEN(4))
    except OSError:
        break
    if not data:
        break
    for level, kind, d in extra:
        fds.frombytes(d[:4])
    k, a, b, c, d = struct.unpack("<IIIII", data[:20])
    if k == 9:
        threading.Thread(target=answer, args=(a, b, data[20:20 + c].decode("utf-8", "replace")), daemon=True).start()
        continue
    if k == 10:
        keep(a, b == 1, data[20:20 + c])
        continue
    if k == 1:
        memory, size = mmap.mmap(fds[0], c * b * d), (a, b, c)
    elif k == 2:
        old, last, count = last, a, count + 1
        if old is not None:
            say(100, old)  # the one before is not needed any more
        print("host: picture %d at %.2f s" % (count, time.time() - begin), flush=True)
    elif k == 7:
        sound = mmap.mmap(fds[0], 4096 + b * 4)
        threading.Thread(target=listen, daemon=True).start()
    elif k == 8:
        playing = bool(a)
        print("host: the sound %s at %.2f s" % ("begins" if a else "rests", time.time() - begin), flush=True)
    elif k == 5:
        print("host: the keyboard is to %s at %.2f s" % ("show" if a else "go", time.time() - begin), flush=True)
    elif k == 4:
        print("host: Back is not the app's affair", flush=True)
    elif k == 3:
        print("host: ended with %x" % a, flush=True)
p.wait()
if sound:
    with wave.open(os.path.join(out, "sound.wav"), "wb") as f:
        f.setparams((2, 2, 48000, 0, "NONE", ""))
        f.writeframes(bytes(heard))
    a = array.array("h", bytes(heard))
    print("host: %.1f s of sound, the loudest %d of 32767, %d gaps" % (len(heard) / 192000, max(map(abs, a), default=0), gaps))
