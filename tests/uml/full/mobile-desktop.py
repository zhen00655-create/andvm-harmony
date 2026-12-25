#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the production compositor, application launcher, input and DSH in UML."""
import argparse,json,os,re,selectors,signal,subprocess,time
from pathlib import Path
from PIL import Image
p=argparse.ArgumentParser();p.add_argument('runner');p.add_argument('library');p.add_argument('image');p.add_argument('out');p.add_argument('--check',choices=('all','graphics','harness'),default='all');a=p.parse_args()
out=Path(a.out).resolve();out.mkdir(parents=True,exist_ok=True)
image=Path(a.image).resolve();frame=out/'frame.bgra';events=out/'input';log=bytearray();report={}
assert re.fullmatch(r'harmosail-vm-[A-Za-z0-9._-]+\.img',image.name), 'Use the production imported-disk naming contract'
env=dict(os.environ,HARMOSAIL_TEST_STARTER=image.name,HARMOSAIL_DATA_DIR=str(image.parent),HARMOSAIL_TEST_MAX_RAM='1',
         HARMOSAIL_GRAPHICS_DIAGNOSTICS='1',HARMOSAIL_TEST_MOBILE_INPUT=str(events),HARMOSAIL_DESKTOP_FRAME=str(frame),EGL_PLATFORM='surfaceless',LIBGL_ALWAYS_SOFTWARE='1')
start=time.monotonic()
with subprocess.Popen([str(Path(a.runner).resolve()),str(Path(a.library).resolve())],env=env,stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,bufsize=0) as guest,selectors.DefaultSelector() as selector:
    selector.register(guest.stdout,selectors.EVENT_READ)
    def read(wait=.1):
        if selector.select(wait):
            data=os.read(guest.stdout.fileno(),65536)
            if not data:raise RuntimeError('Guest exited before verification (status '+str(guest.poll())+')')
            log.extend(data)
    def until(pattern,offset=0,seconds=180):
        deadline=time.monotonic()+seconds
        while not re.search(pattern,re.sub(rb'\x1b\[[0-9;?]*[ -/]*[@-~]',b'',bytes(log[offset:])).replace(b'\r',b''),re.M):
            if time.monotonic()>deadline:raise RuntimeError('Guest checkpoint timed out: '+pattern.decode())
            read(.2)
    def command(line,pattern,seconds=180):
        offset=len(log);guest.stdin.write((line+'\n').encode());until(pattern,offset,seconds);return re.sub(rb'\x1b\[[0-9;?]*[ -/]*[@-~]',b'',bytes(log[offset:])).replace(b'\r',b'')
    def event(text):
        pending=events.with_suffix('.pending');pending.write_text(text+'\n');os.replace(pending,events);deadline=time.monotonic()+10
        while events.exists():
            if time.monotonic()>deadline:raise RuntimeError('Host input was not consumed')
            read(.05)
    def keys(text):
        codes={'\n':40,' ':44,'-':45,'.':55,'/':56}
        for char in text:
            usage=codes.get(char,ord(char)-ord('a')+4)
            event('key '+str(usage));read(.12)
    def chord(modifier,usage):
        event('down '+str(modifier));event('key '+str(usage));event('up '+str(modifier));read(.25)
    def capture(name,previous=None,width=1280,height=960,filled_edges=False,min_changed=100000,light_content=False,home_content=False,tasks_content=False,floating_content=False,terminal_content=False,file_content=False,header_point=None,intact_content=False):
        deadline=time.monotonic()+180
        while time.monotonic()<deadline:
            metadata=Path(str(frame)+'.dimensions')
            frame.unlink(missing_ok=True);metadata.unlink(missing_ok=True);guest.send_signal(signal.SIGUSR1)
            for _ in range(20):
                read(.15)
                if frame.exists() and frame.stat().st_size==width*height*4 and metadata.exists():break
            if frame.exists() and frame.stat().st_size==width*height*4 and metadata.exists():
                if metadata.read_text().split()!=[str(width),str(height)]:continue
                raw=frame.read_bytes();im=Image.frombytes('RGB',(width,height),raw,'raw','BGRX')
                if terminal_content and (max(im.getpixel((width//2,height//2))) > 90 or sum(min(pixel)>160 for pixel in im.crop((0,0,width,90)).getdata())<80):continue
                if tasks_content and im.getpixel((200,90)) != (255,255,255):continue
                corner=im.getpixel((5,100));wallpaper=corner[2]>corner[0]+12 and corner[1]>corner[0]+10
                if file_content and im.getpixel((10,10)) != (228,232,237):continue
                if floating_content and (not wallpaper or im.getpixel((width//2,(height-72)//10+10))!=(228,232,237)):continue
                if header_point and im.getpixel(header_point)!=(228,232,237):continue
                if home_content and not wallpaper:continue
                if light_content and sum(min(pixel)>150 for pixel in im.getdata()) < width*height*.35:continue
                if intact_content and sum(max(pixel)<8 for pixel in im.getdata())>width*height*.005:
                    raise RuntimeError('Black scanout regions after pointer motion: '+name)
                if filled_edges:
                    # This fixture's light Files window must have acknowledged
                    # the new configure, not just be a centered old-size buffer.
                    edges=[im.getpixel((x,y)) for x in (2,width-3) for y in range(2,height-2)]
                    if sum(max(pixel)>32 for pixel in edges) < len(edges)*.9:continue
                if len(set(im.getdata()))>8 and (previous is None or sum(a!=b for a,b in zip(raw,previous))>min_changed):
                    im.save(out/(name+'.png'));return raw
        raise RuntimeError('No application content frame: '+name)
    try:
        until(rb'debian@debian[^\n]*\$ ',seconds=300)
        report['shell_seconds']=time.monotonic()-start
        command('! pgrep -x weston && ! pgrep -x plasmashell && ! pgrep -x kwin_wayland && echo HS_IDLE_OK',rb'^HS_IDLE_OK$')
        command('test -x /run/harmosail/start-app && test -r /run/harmosail/drm-backend.so && echo HS_UPDATED_HELPERS',rb'^HS_UPDATED_HELPERS$')
        if a.check != 'harness':
            command('printf "HarmoSail shared file\\n" > ~/desktop-shared.txt; echo HS_FILE_OK',rb'^HS_FILE_OK$')
            command("sudo sed -i '2a export HARMOSAIL_DESKTOP_DIAGNOSTICS=1' /run/harmosail/start-desktop; echo HS_DIAGNOSTIC_READY",rb'^HS_DIAGNOSTIC_READY$')
            event('mode 1280 960')
            command('/run/harmosail/start-app desktop > /tmp/foot-test.log 2>&1 & echo HS_APP_REQUESTED',rb'^HS_APP_REQUESTED$')
            event('desktop')
            command('for i in $(seq 1 180); do test -S /run/user/$(id -u)/harmosail-wayland && break; sleep 1; done; test -S /run/user/$(id -u)/harmosail-wayland && echo HS_WAYLAND_READY',rb'^HS_WAYLAND_READY$',300)
            command('for i in $(seq 1 90); do pgrep -f "^/run/harmosail/harmosail-desktop$" >/tmp/desktop-pids && break; sleep 1; done; test -s /tmp/desktop-pids && echo HS_LINUX_DESKTOP',rb'^HS_LINUX_DESKTOP$',180)
            home_frame=capture('linux-home')
            event('tap '+str(round(130/640*32767))+' '+str(round(434/480*32767)))
            command('for i in $(seq 1 90); do pgrep -x foot > /tmp/foot-pids && break; sleep 1; done; test -s /tmp/foot-pids && echo HS_FOOT_READY',rb'^HS_FOOT_READY$',180)
            command('grep -q /run/harmosail/drm-backend.so /proc/$(pgrep -x weston)/maps && echo HS_UPDATED_BACKEND',rb'^HS_UPDATED_BACKEND$')
            baseline=capture('application',home_frame,terminal_content=True)
            report['application_frame_seconds']=time.monotonic()-start
            time.sleep(2)
            keys('touch guiok\n')
            command('for i in $(seq 1 30); do test -e ~/guiok && break; sleep 1; done; test -e ~/guiok && echo HS_GRAPHICAL_INPUT_OK',rb'^HS_GRAPHICAL_INPUT_OK$',60)
            command('test -s ~/desktop-shared.txt && kill -0 $(cat /tmp/foot-pids) && echo HS_SESSION_SHARED',rb'^HS_SESSION_SHARED$')
            report['graphics_input']=True;report['shared_terminal_session']=True
            command('XDG_RUNTIME_DIR=/run/user/$(id -u) WAYLAND_DISPLAY=harmosail-wayland GDK_BACKEND=wayland mousepad ~/desktop-shared.txt >/tmp/editor-test.log 2>&1 & echo HS_EDITOR_REQUESTED',rb'^HS_EDITOR_REQUESTED$')
            command('for i in $(seq 1 90); do pgrep -x mousepad >/dev/null && break; sleep 1; done; pgrep -x mousepad >/dev/null && echo HS_EDITOR_READY',rb'^HS_EDITOR_READY$',180)
            editor_frame=capture('editor',baseline,light_content=True)
            time.sleep(2);chord(224,77);keys('edited from graphics\n');chord(224,22)
            command('for i in $(seq 1 30); do grep -q "edited from graphics" ~/desktop-shared.txt && break; sleep 1; done; grep -q "edited from graphics" ~/desktop-shared.txt && echo HS_EDITOR_SAVED',rb'^HS_EDITOR_SAVED$',60)
            report['editor_saved_shared_file']=True
            editor_frame=capture('editor-saved')
            # Files is drawn by the same Linux client, not a third-party window.
            event('tap '+str(round(79/640*32767))+' '+str(round(434/480*32767)))
            files_frame=capture('files',editor_frame,file_content=True)
            command('! pgrep -ix thunar && echo HS_BUILTIN_FILES',rb'^HS_BUILTIN_FILES$')
            report['file_manager_frame']=True
            event('mode 480 800');capture('portrait',width=480,height=800,file_content=True,filled_edges=True)
            event('mode 800 480');capture('landscape',width=800,height=480,file_content=True,filled_edges=True)
            report['live_output_resize']=True
            event('tap '+str(round(222/800*32767))+' '+str(round(434/480*32767)))
            tasks_frame=capture('linux-tasks',width=800,height=480,home_content=True,tasks_content=True)
            event('tap '+str(round(200/800*32767))+' '+str(round(110/480*32767)))
            capture('task-restored',tasks_frame,width=800,height=480,filled_edges=True,file_content=True)
            event('tap '+str(round(222/800*32767))+' '+str(round(434/480*32767)))
            capture('window-controls',width=800,height=480,home_content=True,tasks_content=True)
            event('tap '+str(round(576/800*32767))+' '+str(round(110/480*32767)))
            capture('floating-window',width=800,height=480,floating_content=True)
            report['floating_window']=True
            # Hold a real title-bar contact while the client transfers its grab
            # to Weston; a missing grab surface used to drop subsequent motion.
            event('touch '+str(round(200/800*32767))+' '+str(round(60/480*32767))+' 1')
            deadline=time.monotonic()+1
            while time.monotonic()<deadline:read(.05)
            event('touch '+str(round(240/800*32767))+' '+str(round(90/480*32767))+' 1')
            deadline=time.monotonic()+.3
            while time.monotonic()<deadline:read(.05)
            event('touch '+str(round(240/800*32767))+' '+str(round(90/480*32767))+' 0')
            capture('touch-moved-window',width=800,height=480,header_point=(140,105))
            report['touch_window_move']=True
            event('tap '+str(round(222/800*32767))+' '+str(round(434/480*32767)))
            capture('restore-window-controls',width=800,height=480,home_content=True,tasks_content=True)
            event('tap '+str(round(576/800*32767))+' '+str(round(110/480*32767)))
            capture('maximized-file-window',width=800,height=480,file_content=True)
            event('tap '+str(round(79/800*32767))+' '+str(round(434/480*32767)))
            capture('files-before-hidpi',width=800,height=480,file_content=True)
            event('mode 1280 960');capture('hidpi-files',width=1280,height=960,file_content=True,filled_edges=True)
            # Exercise the physical inner/cover dimensions, not only small
            # portrait/landscape fixtures, while old buffers are still live.
            for cycle in range(2):
                for w,h,label in [(2584,1594,'inner'),(1264,1614,'cover')]:
                    event(f'mode {w} {h}')
                    capture(f'fold-{cycle}-{label}',width=w,height=h,file_content=True,filled_edges=True)
                    for step in range(4):
                        event('mouse 60 30 0')
                        capture(f'fold-{cycle}-{label}-pointer-{step}',width=w,height=h,file_content=True,intact_content=True)
            report['foldable_physical_modes']=True
            command('grep -q virgl /run/user/$(id -u)/harmosail-desktop-renderer && echo HS_VIRGL_CLIENT',rb'^HS_VIRGL_CLIENT$')
            report['client_virgl']=True;report['hidpi_output']=True
            command('kill -0 $(cat /tmp/desktop-pids) && echo HS_SHELL_PRESERVED',rb'^HS_SHELL_PRESERVED$')
            report['linux_shell_touch_and_tasks']=True
            command('kill -0 $(cat /tmp/foot-pids) && pgrep -x mousepad >/dev/null && test -e ~/guiok && echo HS_ALL_APPS_PRESERVED',rb'^HS_ALL_APPS_PRESERVED$')
        if a.check != 'graphics':
            command('nohup dsh web --no-open --host 10.0.2.15 --port 8080 --public-url http://127.0.0.1:8080 --trusted-host 127.0.0.1:8080 > ~/.dsh-web-test.log 2>&1 < /dev/null & echo $! > /tmp/dsh-test.pid; echo HS_DSH_STARTED',rb'^HS_DSH_STARTED$')
            dsh_start=time.monotonic()
            text=command('for i in $(seq 1 900); do grep -q "dsh web: http" ~/.dsh-web-test.log && break; kill -0 $(cat /tmp/dsh-test.pid) 2>/dev/null || break; sleep 1; done; grep "dsh web: http" ~/.dsh-web-test.log; echo HS_DSH_URL_END',rb'^HS_DSH_URL_END$',1000).decode(errors='replace')
            match=re.search(r'dsh web: (http://[^\s]+)',text)
            if not match:raise RuntimeError('DSH did not announce a service URL')
            report['dsh_service_seconds']=time.monotonic()-dsh_start
            from urllib.parse import urlsplit
            url=urlsplit(match[1]);browser_url='http://127.0.0.1:8080'+(url.path or '/')+('?' + url.query if url.query else '')
            (out/'browser-input.json').write_text(json.dumps({'url':browser_url}));os.chmod(out/'browser-input.json',0o600)
            # Browser output is private and sanitized by the probe; no model calls.
            subprocess.run(['node','tests/uml/full/mobile-browser.mjs',str(out)],check=True,timeout=300)
            report['dsh_browser_seconds']=time.monotonic()-dsh_start
            report['dsh_browser']=True
        command('sudo poweroff',rb'Power down',120)
    except Exception:
        try:command('cat /run/user/1000/harmosail-desktop-fault ~/.local/state/harmosail/weston.log /tmp/foot-test.log /tmp/editor-test.log /tmp/editor-open.log /tmp/files-test.log; sudo journalctl -b --no-pager -u getty@tty1 -n 30; echo HS_DIAGNOSTICS',rb'^HS_DIAGNOSTICS$',60)
        except Exception:pass
        raise
    finally:
        guest.kill();(out/'serial.log').write_bytes(log)
        (out/'result.json').write_text(json.dumps(report,indent=2))
        (out/'browser-input.json').unlink(missing_ok=True)
