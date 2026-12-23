import json, os, pathlib, queue, subprocess, tempfile, threading, time

def launch(cmd, env=None):
    p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1, env=env)
    q = queue.Queue()
    threading.Thread(target=lambda: [q.put(line.strip()) for line in p.stdout], daemon=True).start()
    return p, q

def expect(q, part, timeout=8):
    end=time.monotonic()+timeout
    while time.monotonic()<end:
        try: s=q.get(timeout=max(.01,end-time.monotonic()))
        except queue.Empty: break
        if part in s: return s
    raise AssertionError('missing: '+part)

def send(p, s): p.stdin.write(s+'\n');p.stdin.flush()
def cleanup(*ps):
    for p in ps:
        if p.poll() is None: p.terminate()
    for p in ps:
        try: p.wait(timeout=6)
        except subprocess.TimeoutExpired: p.kill();p.wait()

def test_source_discovery():
    root=pathlib.Path(__file__).resolve().parent
    probe=root/'build_probe.cpp'
    assert not probe.exists()
    try:
        probe.write_text('int build_probe() { return 7; }\n')
        with tempfile.TemporaryDirectory() as d:
            subprocess.run(['cmake','-S',str(root),'-B',d,'-DHEADLESS_ONLY=ON','-DCMAKE_EXPORT_COMPILE_COMMANDS=ON'],check=True,stdout=subprocess.DEVNULL)
            commands=json.loads((pathlib.Path(d)/'compile_commands.json').read_text())
            entries=[c for c in commands if pathlib.Path(c['file']).name==probe.name]
            assert len(entries)==6, entries
    finally:
        probe.unlink(missing_ok=True)
    print('CMake: PASS (additional ordinary .cpp included in all six targets)')

test_source_discovery()
for kind in ['mq','fifo','sock']:
    h,hq=launch(['./host_'+kind,'--headless']);c=None
    try:
        expect(hq,'READY pid=');c,cq=launch(['./client_'+kind,str(h.pid)])
        expect(hq,'Client connected');expect(cq,'Connected')
        other=subprocess.run(['./client_'+kind,str(h.pid)],capture_output=True,text=True,timeout=5)
        assert other.returncode!=0 and 'already has a client' in other.stderr
        send(c,'x'*951);expect(cq,'1..950 bytes')
        send(c,'hello world');expect(hq,'Client: hello world');expect(cq,'Client: hello world')
        send(h,'public reply');expect(hq,'Host: public reply');expect(cq,'Host: public reply')
        send(h,'/p private reply');expect(hq,'Host [private]: private reply');expect(cq,'Host [private]: private reply')
        send(c,'/p confidential');expect(hq,'Client [private]: confidential');expect(cq,'Client [private]: confidential')
        send(c,'/q');expect(hq,'Client disconnected');assert c.wait(timeout=5)==0;assert h.wait(timeout=5)==0
    finally: cleanup(*([h,c] if c else [h]))
    h,hq=launch(['./host_'+kind,'--headless'],dict(os.environ,CHAT_TEST_IDLE_SECONDS='2'));c=None
    try:
        expect(hq,'READY pid=');c,cq=launch(['./client_'+kind,str(h.pid)]);expect(cq,'Connected');expect(hq,'inactivity timeout');assert c.wait(timeout=5)==-9;assert h.wait(timeout=5)==0
    finally: cleanup(*([h,c] if c else [h]))
    h,hq=launch(['./host_'+kind,'--headless']);c=None
    try:
        expect(hq,'READY pid=');c,cq=launch(['./client_'+kind,str(h.pid)]);expect(cq,'Connected');send(h,'/q');expect(cq,'Host disconnected');assert c.wait(timeout=5)==0;assert h.wait(timeout=5)==0
    finally: cleanup(*([h,c] if c else [h]))
    h,hq=launch(['./host_'+kind,'--headless']);c=None
    try:
        expect(hq,'READY pid=')
        c,cq=launch(['./client_'+kind,str(h.pid)],dict(os.environ,CHAT_TEST_SEND_DELAY_MS='1000'))
        expect(cq,'Connected')
        send(c,'sent earlier, arrives later');expect(cq,'TEST: message timestamped')
        send(h,'sent later, arrives first');expect(hq,'Host: sent later, arrives first')
        for q in (hq,cq):
            expect(q,'Chat history (chronological):')
            assert q.get(timeout=5)=='Client: sent earlier, arrives later'
            assert q.get(timeout=5)=='Host: sent later, arrives first'
            assert q.get(timeout=5)=='End of history'
        send(c,'/q');expect(hq,'Client disconnected');assert c.wait(timeout=5)==0;assert h.wait(timeout=5)==0
    finally: cleanup(*([h,c] if c else [h]))
    print(kind+': PASS (handshake, second-client rejection, public/private messages, message limit, disconnect, idle timeout, original send-time ordering)')
