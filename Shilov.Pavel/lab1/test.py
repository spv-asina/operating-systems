import datetime, os, pathlib, signal, subprocess, tempfile, time
root = pathlib.Path(__file__).resolve().parent
subprocess.run([str(root/'build.sh')], check=True)
with tempfile.TemporaryDirectory() as d:
    p = pathlib.Path(d); cfg = p/'reminder.conf'; log = p/'notifications.log'; pidfile = p/'reminder.conf.pid'
    cfg.write_text('# test\n')
    env = dict(os.environ, REMINDER_CONFIG=str(cfg), REMINDER_TEST_LOG=str(log), REMINDER_POLL_SECONDS='1')
    def start():
        subprocess.run([str(root/'reminder'), str(cfg)], env=env, check=True, timeout=10)
        return int(pidfile.read_text())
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
    pid=start()
    try:
        add('one shot'); wait_for(lambda:'one shot' in lines())
        add('hourly','-h'); wait_for(lambda:'hourly' in lines())
        time.sleep(2); assert lines().count('one shot')==1 and lines().count('hourly')==1
        cfg.write_text('broken line\n'); os.kill(pid,signal.SIGHUP); time.sleep(.4); assert pidfile.exists()
        cfg.write_text('# clean\n'); replacement=start(); assert replacement!=pid; pid=replacement
        add('new instance'); wait_for(lambda:'new instance' in lines())
        os.kill(pid,signal.SIGTERM); wait_for(lambda:not pidfile.exists()); print('lab1: PASS (start, reload, notification, duplicate suppression, invalid reload, replacement, stop)')
    finally:
        if pidfile.exists(): os.kill(int(pidfile.read_text()),signal.SIGTERM)
