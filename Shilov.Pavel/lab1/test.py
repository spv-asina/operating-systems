import datetime, os, pathlib, signal, subprocess, tempfile, time
root = pathlib.Path(__file__).resolve().parent
subprocess.run([str(root/'build.sh')], check=True)
with tempfile.TemporaryDirectory() as d:
    p = pathlib.Path(d); cfg = p/'reminder.conf'; log = p/'notifications.log'; pidfile = p/'reminder.conf.pid'
    cfg.write_text('# test\n')
    env = dict(os.environ, REMINDER_CONFIG=str(cfg), REMINDER_TEST_LOG=str(log), REMINDER_POLL_SECONDS='1')
    def start():
        subprocess.run([str(root/'reminder'), str(cfg)], env=env, check=True, timeout=10)
        return int(pidfile.read_text().splitlines()[0])
    def wait_for(pred):
        deadline = time.monotonic()+8
        while time.monotonic()<deadline:
            if pred(): return
            time.sleep(.1)
        raise AssertionError('timeout')
    def add(text, flag=None):
        now=datetime.datetime.now()
        if now.second>50: time.sleep(61-now.second); now=datetime.datetime.now()
        args=[str(root/'add_event'), now.strftime('%Y-%m-%d'), now.strftime('%H:%M')]
        if flag: args.append(flag)
        subprocess.run(args+[text], env=env, check=True)
    def lines(): return log.read_text().splitlines() if log.exists() else []
    def alive(pid):
        try:
            state=pathlib.Path(f'/proc/{pid}/stat').read_text().rsplit(')',1)[1].split()[0]
            return state not in ('Z','X')
        except FileNotFoundError: return False
    pid=start()
    try:
        now=datetime.datetime.now()
        if now.second>38: time.sleep(61-now.second)
        add('one shot'); wait_for(lambda:'one shot' in lines())
        add('hourly','-h'); wait_for(lambda:'hourly' in lines())
        time.sleep(1.2); assert lines().count('one shot')==1 and lines().count('hourly')==1
        os.kill(pid,signal.SIGTERM); wait_for(lambda:not pidfile.exists() and not alive(pid))
        pid=start(); time.sleep(1.2)
        assert lines().count('one shot')==1 and lines().count('hourly')==1, lines()
        old=pid
        subprocess.run([str(root/'build.sh')],check=True)
        assert alive(old), 'old daemon stopped during rebuild'
        assert os.readlink(f'/proc/{old}/exe').endswith(' (deleted)'), 'test must replace running executable'
        pid=start(); assert pid!=old; wait_for(lambda:not alive(old))
        time.sleep(1.2); assert lines().count('one shot')==1 and lines().count('hourly')==1, lines()
        add('new instance'); wait_for(lambda:'new instance' in lines())
        cfg.write_text('broken line\n'); os.kill(pid,signal.SIGHUP); time.sleep(.4); assert pidfile.exists()
        os.kill(pid,signal.SIGTERM); wait_for(lambda:not pidfile.exists() and not alive(pid))
        print('lab1: PASS (reload, notification, restart persistence, rebuilt executable replacement, invalid reload, stop)')
    finally:
        if pidfile.exists(): os.kill(int(pidfile.read_text().splitlines()[0]),signal.SIGTERM)
