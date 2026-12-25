"""Runs commands with and without Runtell and prints what differs."""
import ctypes, json, os, pathlib, random, re, shutil, subprocess, sys, time, traceback
from ctypes import wintypes

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent
RUNTELL = str(ROOT / "build" / "bin" / "runtell.exe")
BIN = HERE / "bin"
RV = str(BIN / "rv.exe")
WORK = pathlib.Path("C:/rvwork")
TEMP = pathlib.Path(os.environ["TEMP"])
USER = os.environ["USERNAME"]
BASH = r"C:\Program Files\Git\bin\bash.exe"
sys.stdout.reconfigure(encoding="utf-8", errors="backslashreplace", line_buffering=True)
counter = 0


def clean(text):
    if isinstance(text, bytes):
        text = text.decode("utf-8", "backslashreplace")
    return re.sub("(?i)" + re.escape(USER), "USER", text)


def fresh(name="w"):
    global counter
    counter += 1
    d = WORK / f"{name}{counter}"
    d.mkdir(parents=True)
    return d


def launch(command, cwd, timeout=60, stdin=None, env=None, flags=0, inside=True):
    """Returns code, stdout, stderr, milliseconds. The command is a raw command line."""
    os.chdir(cwd if inside else ROOT)  # where CreateProcess looks for programs
    out, err = open(WORK / "out.bin", "wb"), open(WORK / "err.bin", "wb")
    start = time.perf_counter()
    try:
        p = subprocess.Popen(command, cwd=str(cwd), stdout=out, stderr=err, env=env,
                             stdin=stdin or subprocess.DEVNULL, creationflags=flags)
    except OSError as e:
        return f"cannot start: {e.winerror}", b"", b"", 0
    try:
        code = p.wait(timeout)
    except subprocess.TimeoutExpired:
        code = "HANG"
        subprocess.run(["taskkill", "/T", "/F", "/PID", str(p.pid)], capture_output=True)
    ms = (time.perf_counter() - start) * 1000
    out.close(), err.close()
    return code, (WORK / "out.bin").read_bytes(), (WORK / "err.bin").read_bytes(), ms


def read(record):
    try:
        return [json.loads(l) for l in open(record, encoding="utf-8", errors="surrogateescape")]
    except OSError:
        return []


def gaps(record):
    seen = {}
    for e in record:
        if e["type"] == "gap":
            key = f"{e['reason']}:{'+'.join(e['lost'])}:{(e.get('what') or '').rsplit('/', 1)[-1]}"
            seen[key] = seen.get(key, 0) + 1
    return seen


def compare(name, command, cwd=None, prepare=None, timeout=60, show=False, normal=None, env=None,
            events=None, runtell=RUNTELL, quiet=False, stdin=None):
    results = []
    record = WORK / "x.rec"
    for prefix in ("", f'"{runtell}" -o {record} -- '):
        d = cwd or fresh()
        if prepare:
            prepare(d)
        if record.exists():
            record.unlink()
        code, out, err, ms = launch(prefix + command, d, timeout, env=env,
                                    stdin=open(stdin, "rb") if stdin else None)
        err = re.split(rb"\r?\nruntell: ", err)[0] if prefix else err
        if normal:
            out, err = normal(out), normal(err)
        results.append((code, out, err.rstrip(), ms))
    a, b = results
    r = read(record)
    same = a[:3] == b[:3]
    if quiet and same:
        return True, r
    kinds = [w for w, x, y in zip(("code", "stdout", "stderr"), a, b) if x != y]
    print(f"{'same' if same else 'DIFFERENT ' + ','.join(kinds)} | {name} | code {a[0]} / {b[0]} | "
          f"{a[3]:.0f} / {b[3]:.0f} ms | gaps {gaps(r) or '-'}"
          f"{'' if r and r[-1]['type'] == 'end' else ' | no complete record'}")
    if not same or show:
        for title, x in (("without", a), ("with", b)):
            print(f"    {title}: {clean(x[1])[:3500]!r}" if not show else
                  f"  --- {title}\n{clean(x[1])[:6000]}")
            if x[2]:
                print(f"    {title} stderr: {clean(x[2])[:800]!r}")
    if events is not None:
        for e in r:
            if e["type"] == "file" and events and not any(x in e["path"] for x in events):
                continue
            if e["type"] in ("header", "end"):
                continue
            print("     ", clean(json.dumps({k: v for k, v in e.items() if k != "t"},
                                            ensure_ascii=False))[:300])
    return same, r


def summary(name, command, prepare):
    d = fresh()
    prepare(d)
    code, out, err, _ = launch(f'"{RUNTELL}" -- {command}', d)
    print(f"summary of {name}\n" + clean(err))


def section(function):
    print(f"\n######## {function.__name__}: {function.__doc__}")
    try:
        function()
    except Exception:
        traceback.print_exc(file=sys.stdout)
    sys.stdout.flush()


# ------------------------------------------------------------------------------------------

def quoting():
    "command lines of programs that do not split them like the C runtime"
    def files(d):
        (d / "f.txt").write_text("foo bar\nbaz\n")
        (d / "p.cmd").write_text("@echo off\necho 1[%1] 2[%2] all[%*]\n")
        (d / "e1.cmd").write_text("@cmd /c exit 7\n")
        (d / "e2.cmd").write_text("@call :s\n@exit /b\n:s\n@exit /b 8\n")
        (d / "e3.cmd").write_text("@no-such-program 2>nul\n")
        (d / "e4.cmd").write_text("@exit 9\n")
        (d / "e5.cmd").write_text("@exit /b -1\n")
        (d / "p0.cmd").write_text("@echo off\necho 0[%0] f0[%~nx0] line[%cmdcmdline%]\n")
    for c in ['find "foo" f.txt', 'cmd /c echo "ab"', 'cmd /c if ""=="" echo empty',
              'cmd /c "echo "a b" & echo c"', 'cmd /c echo a^&b', 'cmd /c "echo a & echo b"',
              'cmd /c echo %OS%', 'cmd /c "exit 3"', 'cmd /c exit 3', 'cmd /c start "" /b cmd /c echo x',
              'findstr /c:"foo bar" f.txt', 'findstr "foo bar" f.txt',
              'powershell -NoProfile -Command "Write-Output \'a b\'"',
              'powershell -NoProfile -Command Write-Output "\'a  b\'"',
              'cmd /c for %i in ("a","b") do @echo %i',
              'cmd /s /c ""p.cmd" "x y""', 'forfiles /m f.txt /c "cmd /c echo @file"',
              f'"{RV}" raw a "b" "c d" e"f g"h /x="y z" "" \'q\' "tab\t"',
              f'"{RV}" raw "a\\\\" b\\"c "d""e"', 'cscript //nologo x.js "a"',
              '.\\p.cmd a b', '.\\p.cmd "a b"', '.\\p.cmd a=b c,d', '.\\p.cmd -Dx=y', '.\\p.cmd caf\u00e9',
              '.\\p.cmd "a&b"', '.\\p.cmd [x] {y} a!b ~z', '.\\p0.cmd', '.\\e1.cmd', '.\\e2.cmd', '.\\e3.cmd', '.\\e4.cmd', '.\\e5.cmd',
              f'"{RV}" raw caf\u00e9 \U0001f600 \u65e5', f'"{RV}" raw half\ud83d']:
        try:
            compare(clean(repr(c)), c, prepare=files)
        except UnicodeError as e:
            print("cannot run", ascii(c), e)


def fuzz():
    "random arguments for a program and for batch files; none may become a command"
    rng = random.Random(20261225)
    tokens = ['"', '%', '^', '&', '|', '<', '>', '!', '(', ')', ' ', ',', ';', '=', '\\', "'", '`',
              '~', ':', 'cd', 'OS', '*', '1', 'a', '\u00e9', '\t', ' & echo x>injected & ', '%OS%',
              '%cd:~,%', '\u2028', '\u00a0', '\uff02', '\u201c', '\x0b', '\x0c', '\x1a', '\x07', '@',
              '%~1', '%%', '""', '\\"', '%1', '%=x%', '\x85', '^"', 'rem ', '::']
    d = fresh("fuzz")
    (d / "s.cmd").write_text(f'@echo off\r\n"{RV}" argv got.bin %*\r\n')
    (d / "t.cmd").write_text(f'@echo off\r\n"{RV}" argv got.bin "%~1" "%~2" %3\r\nshift\r\nset "v=%~1"\r\n')
    (d / "u.cmd").write_text(f'@setlocal enabledelayedexpansion\r\n@call "{d}\\s.cmd" %*\r\n')
    bad = {}
    n = 0
    end = time.time() + 75
    before = sorted(os.listdir(d))
    while time.time() < end:
        arguments = ["".join(rng.choice(tokens) for _ in range(rng.randint(0, 6)))
                     for _ in range(rng.randint(1, 4))]
        for target in (f'"{RV}" argv got.bin', "s.cmd", "t.cmd", "u.cmd"):
            n += 1
            (d / "got.bin").unlink(missing_ok=True)
            line = f'"{RUNTELL}" -- {target if target[0] == chr(34) else chr(46) + chr(92) + target} ' \
                   + subprocess.list2cmdline(arguments)
            code, out, err, _ = launch(line, d, 30)
            got = (d / "got.bin").read_bytes().decode("utf-16-le", "surrogatepass").split("\n")[:-1] \
                if (d / "got.bin").exists() else None
            extra = [x for x in os.listdir(d) if x not in before and x != "got.bin"]
            if extra:
                print("INJECTED", target, ascii(arguments), ascii(extra), code)
                for x in extra:
                    os.remove(d / x)
            if target in ("t.cmd", "u.cmd"):
                continue
            if got != arguments and not (code == 126 and "\n" in "".join(arguments)):
                bad.setdefault(target, []).append((arguments, got, code, clean(err)[:200]))
    print(f"{n} runs")
    for target, list_ in bad.items():
        print(f"{target}: {len(list_)} arrive differently")
        for x in list_[:6]:
            print("   ", ascii(x))


def lookup():
    "finding commands"
    apps = pathlib.Path(os.environ["LOCALAPPDATA"]) / "Microsoft" / "WindowsApps"
    print("aliases:", sorted(x.name for x in apps.iterdir()) if apps.exists() else "no directory")
    if apps.exists():
        for x in sorted(apps.iterdir()):
            if x.name.lower() in ("winget.exe", "python.exe", "python3.exe", "wt.exe", "bash.exe"):
                compare("alias " + x.name, f'"{x}" --version')
                compare("alias as a child " + x.name, f'cmd /c {x.name} --version')
    d = fresh("look")
    long = d
    for _ in range(6):
        long = long / ("d" * 50)
    os.makedirs("\\\\?\\" + str(long))
    shutil.copy(RV, "\\\\?\\" + str(long / "rv.exe"))
    pathlib.Path("\\\\?\\" + str(long / "s.cmd")).write_text("@exit /b 4\n")
    names = {"space dir": "a b", "amp": "a&b", "caret": "a^b", "percent": "100%", "percent name": "%OS%",
             "paren": "a (x86)", "exclamation": "a!b", "russian": "\u043f\u0430\u043f\u043a\u0430",
             "equals": "a=b", "comma": "a,b", "quote": "it's"}
    for title, n in names.items():
        (d / n).mkdir()
        shutil.copy(RV, d / n / "rv.exe")
        (d / n / "s.cmd").write_text("@exit /b %1\n")
        compare(f"program in {title}", f'"{d / n}\\rv.exe" exit 5', cwd=d)
        compare(f"batch in {title}", f'"{d / n}\\s.cmd" 6', cwd=d)
    compare("long path, program", f'"{long}\\rv.exe" exit 5', cwd=d)
    compare("long path with prefix", f'"\\\\?\\{long}\\rv.exe" exit 5', cwd=d)
    compare("long path, batch", f'"{long}\\s.cmd"', cwd=d)
    compare("prefix", f'"\\\\?\\{RV}" exit 5', cwd=d)
    unc = "\\\\localhost\\" + str(d).replace(":", "$")
    compare("UNC program", f'"{unc}\\a b\\rv.exe" exit 5', cwd=d)
    compare("UNC batch", f'"{unc}\\a b\\s.cmd" 6', cwd=d)
    compare("UNC directory", f'"{RV}" touch here.txt 5', cwd=unc, events=["here"])
    subprocess.run(["cmd", "/c", "mklink", str(d / "link.exe"), RV], capture_output=True)
    subprocess.run(["cmd", "/c", "mklink", "/J", str(d / "junction"), str(d / "a b")],
                   capture_output=True)
    compare("symbolic link", f'"{d}\\link.exe" exit 5', cwd=d)
    compare("junction", f'"{d}\\junction\\rv.exe" exit 5', cwd=d)
    compare("slashes", f'"{str(d).replace(chr(92), "/")}/a b/rv.exe" exit 5', cwd=d)
    compare("no extension", f'"{d}\\a b\\rv" exit 5', cwd=d)
    compare("trailing dot", f'"{d}\\a b\\rv.exe." exit 5', cwd=d)
    compare("batch with trailing dot", f'"{d}\\a b\\s.cmd." 6', cwd=d)
    drive = str(d)[:2]
    compare("from the root", f'"{str(d)[2:]}\\a b\\rv.exe" exit 5', cwd=d)
    compare("relative to the drive", f'"{drive}a b\\rv.exe" exit 5', cwd=d)
    for title, change in {"PATHEXT unset": {"PATHEXT": None}, "PATHEXT empty": {"PATHEXT": ""},
                          "PATHEXT without EXE": {"PATHEXT": ".BAT"},
                          "PATH with quotes": {"PATH": f'"{d}\\a b";C:\\Windows\\System32'},
                          "PATH with a relative directory": {"PATH": "a b"}}.items():
        env = dict(os.environ)
        for k, v in change.items():
            env.pop(k, None)
            if v is not None:
                env[k] = v
        env["SystemRoot"] = "C:\\Windows"
        p = subprocess.run([RUNTELL, "rv", "exit", "5"], cwd=d, env=env, capture_output=True)
        q = subprocess.run([RUNTELL, ".\\a b\\rv.exe", "exit", "5"], cwd=d, env=env, capture_output=True)
        print(f"{title}: rv {p.returncode}, .\\a b\\rv.exe {q.returncode}")


def policies():
    "children with mitigation policies must start as they do without Runtell"
    compare("policies", f'"{RV}" policies', show=True, timeout=300)
    unc = "\\\\localhost\\" + str(RUNTELL).replace(":", "$")
    compare("Runtell on a share", f'"{RV}" exit 5', runtell=unc)
    compare("policies, Runtell on a share", f'"{RV}" policies', runtell=unc, timeout=300)


def variants():
    "programs that were linked in unusual ways"
    for x in sorted(BIN.glob("v-*.exe")):
        compare(x.name, f'"{x}" touch new.txt 5', events=["new"])
        compare(x.name + " as a child", f'cmd /c ""{x}" touch new.txt 5"', events=["new"])
    csc = r"C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
    d = fresh("net")
    (d / "h.cs").write_text('class P { static int Main() { System.IO.File.WriteAllText("new.txt", ""); '
                            'System.Console.WriteLine(System.IntPtr.Size); return 9; } }')
    for p in ("anycpu", "anycpu32bitpreferred", "x86", "x64"):
        subprocess.run([csc, "/nologo", f"/platform:{p}", f"/out:{p}.exe", "h.cs"], cwd=d,
                       capture_output=True)
        compare(".NET " + p, f'"{d}\\{p}.exe"', cwd=d, events=["new"])


def native():
    "NtCreateUserProcess with few access rights"
    compare("all rights", f'"{RV}" native 1fffff 1fffff', show=True)
    compare("thread: only wait", f'"{RV}" native 1fffff 100000', show=True)
    compare("process: only wait", f'"{RV}" native 100000 1fffff', show=True)
    compare("both", f'"{RV}" native 101000 100000', show=True)


def inside():
    "what a program notices about itself"
    def garbage(d):
        (d / "garbage.dll").write_text("not a library")
    compare("errors", f'"{RV}" errors', prepare=garbage)
    compare("handles", f'"{RV}" handles', show=True)
    compare("leak", f'"{RV}" leak', show=True)
    compare("exceptions", f'"{RV}" exceptions', show=True)
    compare("watching", f'"{RV}" watching', show=True)
    compare("jobs", f'"{RV}" jobs', show=True)
    compare("debug", f'"{RV}" debug', show=True)
    compare("stack", f'"{RV}" stack', show=True, timeout=200)
    compare("environment", f'"{RV}" envhash', cwd=WORK)
    compare("environment in a batch file", f'cmd /c ""{RV}" envhash"', cwd=WORK)
    compare("address space, 64", f'"{RV}" space 400000', show=True, timeout=120)
    compare("address space, 32", f'"{BIN}\\rv32.exe" space 1300000', show=True, timeout=200)


def loading():
    "libraries that are opened but not loaded, or loaded as data"
    def files(d):
        (d / "garbage.dll").write_text("not a library")
        shutil.copy(r"C:\Windows\SysWOW64\version.dll", d / "other-machine.dll")
        shutil.copy(BIN / "needs.dll", d / "needs.dll")
        for i in range(5):
            shutil.copy(r"C:\Windows\System32\version.dll", d / f"data{i}.dll")
    compare("load", f'"{RV}" load .\\garbage.dll 0 .\\other-machine.dll 0 .\\needs.dll 0 .\\data0.dll 2 '
            '.\\data1.dll 20 .\\data2.dll 40 .\\data3.dll 1 .\\data4.dll 0', prepare=files, show=True,
            events=["garbage", "other-machine", "needs", "gone", "data"])


def paths():
    "one file under several names"
    def tree(d):
        (d / "real").mkdir()
        (d / "real" / "old.txt").write_text("x")
        subprocess.run(["cmd", "/c", "mklink", "/J", str(d / "j"), str(d / "real")], capture_output=True)
        subprocess.run(["cmd", "/c", "mklink", "/D", str(d / "s"), "real"], capture_output=True)
        (d / "a long directory name").mkdir()
        (d / "a long directory name" / "f.txt").write_text("x")
    every = [".txt", "/real", "/j", "/s", "long", "LONG"]
    compare("junction", 'cmd /c "echo x>j\\new.txt & del j\\new.txt & dir /b j >nul & ren j\\old.txt o2.txt"',
            prepare=tree, events=every)
    compare("link", 'cmd /c "echo x>s\\new.txt & del s\\new.txt"', prepare=tree, events=every)
    compare("short name", 'cmd /c "echo x>ALONGD~1\\new.txt & del ALONGD~1\\new.txt"', prepare=tree,
            events=every)
    compare("case", 'cmd /c "echo x>Case.txt & type CASE.TXT & del case.TXT"', prepare=tree, events=every)
    for c in ("delete", "move"):
        extra = " j\\moved.txt" if c == "move" else ""
        compare(c + " through a junction", f'cmd /c "echo x>j\\new.txt & "{RV}" {c} j\\new.txt{extra}"',
                prepare=tree, events=every)
        summary(c + " through a junction", f'cmd /c "echo x>j\\new.txt & "{RV}" {c} j\\new.txt{extra}"', tree)
    d = fresh("sub")
    tree(d)
    subprocess.run(["subst", "X:", str(d)])
    summary("delete on a substituted drive", f'cmd /c "echo x>X:\\new.txt & "{RV}" delete X:\\new.txt"', tree)
    subprocess.run(["subst", "X:", str(d)])
    compare("substituted drive", 'cmd /c "echo x>X:\\new.txt & del X:\\new.txt & dir /b X:\\ >nul"',
            events=[".txt", "X:", "sub"])
    compare("in a substituted drive", 'cmd /c "echo x>new.txt & del new.txt"', cwd="X:\\", events=[".txt"])
    subprocess.run(["subst", "X:", "/d"])
    volume = subprocess.run(["mountvol", "C:", "/L"], capture_output=True, text=True).stdout.strip()
    d = fresh("vol")
    print("volume", volume[:12])
    compare("volume path", f'"{RV}" touch {volume}{str(d)[3:]}\\v.txt', events=["v.txt"])
    compare("device path", f'"{RV}" touch \\\\.\\{d}\\v.txt', events=["v.txt"])
    compare("UNC", f'"{RV}" touch \\\\localhost\\{str(d).replace(":", "$")}\\v.txt', events=["v.txt"])
    if os.path.exists("D:\\"):
        os.makedirs("D:\\rvmove", exist_ok=True)
        compare("move to another disk", f'"{RV}" move m.txt D:\\rvmove\\m.txt',
                prepare=lambda d: (d / "m.txt").write_text("x"), events=["m.txt"])
        shutil.rmtree("D:\\rvmove")
    compare("permissions", 'icacls p.txt /grant *S-1-1-0:R /q',
            prepare=lambda d: (d / "p.txt").write_text("x"), events=["p.txt"])
    summary("permissions", 'icacls p.txt /grant *S-1-1-0:R /q', lambda d: (d / "p.txt").write_text("x"))
    compare("attributes", 'attrib +r p.txt', prepare=lambda d: (d / "p.txt").write_text("x"),
            events=["p.txt"])
    compare("stream", 'cmd /c "echo x>p.txt:extra & more <p.txt:extra >nul"', events=["p.txt"])


def disturbed():
    "the command deletes Runtell's own files, or its own directory"
    compare("cleaning %TEMP%",
            f'cmd /c "del /q /s %TEMP%\\runtell-*.* >nul 2>&1 & for /d %i in (%TEMP%\\runtell-*) do '
            f'@rd /s /q %i >nul 2>&1 & "{RV}" touch after.txt 5 & "{RV}" touch later.txt 6"',
            events=["after", "later"])
    compare("cleaning %TEMP% by name",
            f'cmd /c "del /q /s %TEMP%\\*.ev >nul 2>&1 & "{RV}" touch after.txt 5 & "{RV}" touch later.txt 6"',
            events=["after", "later"])
    for title, c in {"rd": 'cmd /c "cd .. & rd /s /q {0} & if exist {0} echo still there"',
                     "ren": 'cmd /c "cd .. & ren {0} {0}-x & if exist {0} echo still there"'}.items():
        for prefix in ("", f'"{RUNTELL}" -- '):
            parent = fresh("own")
            (parent / "inner").mkdir()
            code, out, err, _ = launch(prefix + c.format("inner"), parent / "inner", inside=False)
            print(f"{title} of its own directory, {'with' if prefix else 'without'}:", code,
                  clean(out), clean(err)[:200].splitlines()[:2])


def temporary():
    "other temporary directories"
    d = fresh("temporary")
    for title, name in {"non-ASCII": "\u043f\u0430\u043f\u043a\u0430", "spaces": "a b", "missing": None}.items():
        t = d / (name or "missing")
        if name:
            t.mkdir()
        env = dict(os.environ, TEMP=str(t), TMP=str(t))
        code, out, err, _ = launch(f'"{RUNTELL}" -o t.rec -- "{RV}" touch t.txt 5', d, env=env)
        print(title, code, gaps(read(d / "t.rec")), clean(err)[:200] if code != 5 else "", list(t.iterdir()) if name else "")


def left_over():
    "permissions, raw arguments on disk, cleaning"
    for x in TEMP.glob("runtell-*"):
        shutil.rmtree(x, ignore_errors=True)
    d = fresh("left")
    secret = b"hunter2hunter2"
    p = subprocess.Popen([RUNTELL, "-o", "r.rec", RV, "sleep", "4000", "--password=" + secret.decode()],
                         cwd=d, stderr=subprocess.DEVNULL)
    time.sleep(1.5)

    def look(when):
        for s in TEMP.glob("runtell-*"):
            print(when, "session", re.sub("[0-9a-f]+-[0-9a-f]+$", "N", s.name))
            for f in [s, *s.rglob("*")]:
                acl = subprocess.run(["icacls", str(f)], capture_output=True, text=True).stdout
                rights = re.findall(r"([^\s\\:]+(?: [^\s\\:]+)*):(\([^\r\n]*\))", acl)
                try:
                    raw = secret in f.read_bytes() if f.is_file() else ""
                except OSError as e:
                    raw = e.strerror
                print("   ", "file" if f.is_file() else "dir ", re.sub("[0-9a-f]{3,}", "N", f.name),
                      clean(str(rights)), "secret inside:", raw)
    look("running")
    p.kill()
    p.wait()
    time.sleep(0.5)
    look("killed")
    time.sleep(3.5)
    subprocess.run([RUNTELL, "-o", "r.rec", RV, "exit", "0"], cwd=d, stderr=subprocess.DEVNULL)
    print("after the next run:", len(list(TEMP.glob("runtell-*"))), "sessions left")
    acl = subprocess.run(["icacls", str(d / "r.rec")], capture_output=True, text=True).stdout
    print("record:", clean(acl.replace(str(d), "")).split("Successfully")[0].strip())

    # Things that look like ours.
    lock = "This directory belongs to a Runtell that is running.\r\n"
    precious = fresh("precious")
    (precious / "keep.txt").write_text("x")
    (precious / "sub").mkdir()
    (precious / "sub" / "keep.txt").write_text("x")

    def fake(name, text=lock, inner="dir"):
        s = TEMP / name
        s.mkdir()
        if text is not None:
            with open(s / "runtell.lock", "w", newline="") as f:
                f.write(text)
        (s / "mine.txt").write_text("x")
        if inner == "dir":
            (s / "session").mkdir()
            (s / "session" / "a.ev").write_text("x")
            subprocess.run(["cmd", "/c", "mklink", "/J", str(s / "session" / "j"), str(precious)],
                           capture_output=True)
            subprocess.run(["cmd", "/c", "mklink", "/D", str(s / "session" / "d"), str(precious)],
                           capture_output=True)
            subprocess.run(["cmd", "/c", "mklink", str(s / "session" / "f"), str(precious / "keep.txt")],
                           capture_output=True)
        elif inner == "junction":
            subprocess.run(["cmd", "/c", "mklink", "/J", str(s / "session"), str(precious)],
                           capture_output=True)
    fake("runtell-1a-1")
    fake("runtell-1a-2", inner="junction")
    fake("runtell-1a-3", text="something else")
    fake("runtell-1a-4", text=None)
    fake("runtell-notes")
    fake("runtell-1a-2b.bak")
    subprocess.run(["cmd", "/c", "mklink", "/J", str(TEMP / "runtell-1a-5"), str(precious)],
                   capture_output=True)
    for s in TEMP.glob("runtell-*"):  # as the user would own them
        subprocess.run(["icacls", str(s), "/setowner", USER, "/q"], capture_output=True)
    for _ in range(3):
        subprocess.run([RUNTELL, RV, "exit", "0"], cwd=d, stderr=subprocess.DEVNULL)
    for s in sorted(TEMP.glob("runtell-*")):
        try:
            print("left:", s.name, sorted(x.name for x in s.iterdir()))
        except OSError as e:
            print("left:", s.name, e.strerror)
    print("precious:", sorted(str(x.relative_to(precious)) for x in precious.rglob("*")))
    for s in TEMP.glob("runtell-*"):
        subprocess.run(["cmd", "/c", "rd", "/s", "/q", str(s)], capture_output=True)


def ending():
    "processes that end while their threads are busy"
    bad = 0
    slow = 0
    for i in range(150):
        d = WORK / "churn"
        d.mkdir(exist_ok=True)
        code, out, err, ms = launch(f'"{RUNTELL}" -- "{RV}" churn {i % 40}', d, 30)
        slow = max(slow, ms)
        if code != 7:
            bad += 1
            print("ended with", code, clean(err)[:300])
            if bad > 5:
                break
    print(f"{bad} of 150 ended differently, slowest {slow:.0f} ms")


def forks():
    "Git Bash copies processes; a library that lies in the way breaks that"
    script = ('for i in $(seq 250); do x=$(echo $i | cat | tr 0-9 a-j); y="$y$x"; done; echo ${#y}; '
              'perl -e \'for (1..60) { my $p = fork; die "no fork" unless defined $p; if (!$p) { exit 3 } '
              'waitpid $p, 0; $s += $? >> 8 } print "$s\\n"\'; '
              'perl -MPOSIX -MSocket -MData::Dumper -MEncode -MStorable -MList::Util -e '
              '\'for (1..60) { my $p = fork; die unless defined $p; if (!$p) { exit 2 } waitpid $p, 0; '
              '$s += $? >> 8 } print "$s\\n"\'; git --version | wc -l; find /etc -name "p*" | head -3 | wc -l')
    d = fresh("fork")
    (d / "f.sh").write_text(script + "\n", newline="\n")
    for _ in range(2):
        compare("forks", f'"{BASH}" f.sh', cwd=d, timeout=300, show=True)


def real():
    "programs from the runner"
    d = fresh("real")
    (d / "t.html").write_text("<title>x</title><p id=a>1</p><script>a.textContent=1+1</script>")
    (d / "h.c").write_text('#include <stdio.h>\nint main(void) { puts("hi"); return 4; }\n')
    (d / "H.java").write_text('class H { public static void main(String[] a) throws Exception { '
                              'System.out.println(new ProcessBuilder("cmd", "/c", "exit 3").start().waitFor()); } }')
    (d / "h.rs").write_text('fn main() { println!("hi"); std::process::exit(4); }')
    (d / "h.go").write_text('package main\nimport "fmt"\nfunc main() { fmt.Println("hi") }\n')
    (d / "m.py").write_text("import multiprocessing as m\ndef f(x): return x * x\n"
                            "if __name__ == '__main__':\n    print(m.Pool(4).map(f, range(9)))\n")
    chrome = r"C:\Program Files\Google\Chrome\Application\chrome.exe"
    edge = r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"
    firefox = r"C:\Program Files\Mozilla Firefox\firefox.exe"
    page = "file:///" + str(d / "t.html").replace("\\", "/")
    flags = "--headless --disable-gpu --no-first-run --disable-extensions"
    each = [("chrome", f'"{chrome}" {flags} --user-data-dir="{d}\\c" --dump-dom {page}'),
            ("edge", f'"{edge}" {flags} --user-data-dir="{d}\\e" --dump-dom {page}'),
            ("firefox", f'"{firefox}" --headless --no-remote --profile "{d}\\ff" --screenshot "{d}\\s.png" {page}'),
            ("java", "java H.java"), ("go", "go run h.go"), ("rustc", "rustc h.rs -o h-rs.exe"),
            ("rust program", "h-rs.exe"), ("gcc", "gcc h.c -o h-gcc.exe"), ("gcc program", ".\\h-gcc.exe"),
            ("multiprocessing", "python m.py"), ("dotnet", "dotnet --version"),
            ("winget", "winget --version"), ("choco", "choco --version"), ("ruby", 'ruby -e "puts `cmd /c echo 1`"'),
            ("php", 'php -r "echo 1;"'), ("strawberry perl", r'C:\Strawberry\perl\bin\perl.exe -e "print 1"'),
            ("7z", "7z i"), ("gh", "gh --version"), ("mvn", "mvn -v"), ("docker", "docker --version"),
            ("curl", "curl --version"), ("tar", "tar --version"), ("ssh", "ssh -V"),
            ("ps 32", r'C:\Windows\SysWOW64\cmd.exe /c C:\Windows\Sysnative\cmd.exe /c exit 6'),
            ("Start-Process", 'powershell -NoProfile -Command "(Start-Process cmd -Arg \'/c exit 5\' -Wait -PassThru).ExitCode"'),
            ("Start-Job", 'powershell -NoProfile -Command "Start-Job { 1+1 } | Receive-Job -Wait"'),
            ("Add-Type", 'powershell -NoProfile -Command "Add-Type \'public class A { public static int B() { return 7; } }\'; [A]::B()"'),
            ("sort", "sort"), ("nested", f'"{RUNTELL}" -- "{RV}" touch nested.txt 5')]
    normal = lambda b: re.sub(rb"\d{3,}|\d+\.\d+ ?m?s", b"N", b)
    for name, c in each:
        def prepare(_):
            for x in ("c", "e", "ff"):
                shutil.rmtree(d / x, ignore_errors=True)
            (d / "ff").mkdir()
        compare(name, c, cwd=d, prepare=prepare, timeout=120, normal=normal,
                stdin=str(d / "h.c") if name == "sort" else None)
    print("screenshot", (d / "s.png").exists())


def left_processes(name):
    time.sleep(4)
    script = ("Get-Process " + name + " -ErrorAction SilentlyContinue | ForEach-Object { "
              "$_.Threads | ForEach-Object { \"$($_.ThreadState) $($_.WaitReason)\" } } | Group-Object | "
              "ForEach-Object { \"$($_.Count) threads: $($_.Name)\" }")
    r = subprocess.run(["powershell", "-NoProfile", "-Command", script], capture_output=True, text=True)
    n = subprocess.run(["tasklist", "/fi", f"imagename eq {name}.exe", "/nh"], capture_output=True,
                       text=True).stdout.count(name + ".exe")
    subprocess.run(["taskkill", "/f", "/im", name + ".exe"], capture_output=True)
    return f"{n} left after 4 s; {r.stdout.strip().splitlines()}"


def orphans():
    "a program ends while one of its threads is starting another program"
    d = fresh("orphans")
    (d / "spawn.py").write_text(
        "import os, subprocess, sys, threading, time\n"
        "def f():\n    for _ in range(100): subprocess.Popen([sys.argv[1], 'exit', '0'], stdout=sys.stdout)\n"
        "for _ in range(4): threading.Thread(target=f, daemon=True).start()\n"
        "time.sleep(float(sys.argv[2]))\nos._exit(7)\n")
    for prefix in ("", f'"{RUNTELL}" -- ', "", f'"{RUNTELL}" -- '):
        which = "with" if prefix else "without"
        for i in range(60):
            launch(f'{prefix}"{RV}" churn {i % 40}', d, 30)
        print("threads in C,", which, "60 runs:", left_processes("rv"))
        for i in range(40):
            launch(f'{prefix}"{sys.executable}" spawn.py "{RV}" {0.05 + i / 400}', d, 30)
        print("threads in Python,", which, "40 runs:", left_processes("rv"))
    for prefix in ([], [RUNTELL, "-o", str(d / "o.rec"), "--"]):
        hangs = 0
        for i in range(20):
            p = subprocess.Popen(prefix + [sys.executable, "spawn.py", RV, str(0.05 + i / 400)], cwd=d,
                                 stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
            try:
                p.communicate(timeout=8)
            except subprocess.TimeoutExpired:
                hangs += 1
                if hangs == 1 and prefix:
                    print("gaps", gaps(read(d / "o.rec")))
                subprocess.run(["taskkill", "/f", "/im", "rv.exe"], capture_output=True)
                try:
                    p.communicate(timeout=10)
                except subprocess.TimeoutExpired:
                    print('still open')
        print("reading its output through a pipe,", "with" if prefix else "without",
              f"- {hangs} of 20 never end")


def policy_gaps():
    "which children are seen, and is there a gap for the others"
    same, r = compare("policies", f'"{RV}" policies', timeout=300, quiet=True)
    names, seen, gap = {}, set(), {}
    for e in r:
        if e["type"] == "process" and e.get("argv") and len(e["argv"]) > 2 and "policy-" in e["argv"][2]:
            names[e["proc"]] = int(re.search(r"policy-(\d+)", e["argv"][2]).group(1))
        if e["type"] == "file" and "policy-" in e["path"]:
            seen.add(names.get(e["proc"]))
        if e["type"] == "gap":
            gap[names.get(e["proc"])] = e["reason"]
    print("written files seen:", sorted(seen, key=str))
    print("gaps:", gap)
    print("neither:", [n for n in names.values() if n not in seen and n not in gap])


def exploit_protection():
    "settings of Windows for one program, by its name"
    d = fresh("exploit")
    for exe, source in {"rvm.exe": "v-plain.exe", "rvm32.exe": "rv32.exe"}.items():
        shutil.copy(BIN / source, d / exe)
        for m in ("EnableExportAddressFilter", "EnableExportAddressFilterPlus", "EnableImportAddressFilter",
                  "EnableRopStackPivot", "EnableRopCallerCheck", "EnableRopSimExec", "SEHOP",
                  "EnforceModuleDependencySigning", "DisallowChildProcessCreation", "StrictHandle",
                  "RequireInfo", "BlockDynamicCode", "BlockRemoteImageLoads", "StrictCFG"):
            r = subprocess.run(["powershell", "-NoProfile", "-Command",
                                f"Set-ProcessMitigation -Name {exe} -Enable {m}"], capture_output=True, text=True)
            if r.returncode or r.stderr:
                print(m, "cannot be set:", clean(r.stderr)[:100].splitlines()[:1])
                continue
            compare(f"{exe} {m}", f'"{d}\\{exe}" touch x.txt 5', timeout=8)
            subprocess.run(["powershell", "-NoProfile", "-Command",
                            f"Set-ProcessMitigation -Name {exe} -Remove"], capture_output=True)
        key = r"HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Image File Execution Options" + "\\" + exe
        subprocess.run(["reg", "add", key, "/v", "GlobalFlag", "/t", "REG_SZ", "/d", "0x02000000", "/f"],
                       capture_output=True)
        subprocess.run(["reg", "add", key, "/v", "PageHeapFlags", "/t", "REG_SZ", "/d", "0x3", "/f"],
                       capture_output=True)
        compare(f"{exe} page heap", f'"{d}\\{exe}" touch x.txt 5', timeout=8)
        subprocess.run(["reg", "delete", key, "/f"], capture_output=True)


def silent():
    "what happens without a trace"
    def files(d):
        (d / "p.txt").write_text("x")
        (d / "garbage.dll").write_text("not a library")
    def count(r, *words):
        return [f"{e['op']} {e['result']} {e['path']}" + (f" -> {e['to']}" if e.get("to") else "")
                for e in r if e["type"] == "file" and e["path"].startswith("$PROJECT") and
                any(w in e["path"] for w in words)]
    for c in ('icacls p.txt /grant *S-1-1-0:R /q', 'icacls p.txt /setowner *S-1-5-32-544 /q', 'takeown /f p.txt',
              'attrib +h p.txt', 'compact /c /q p.txt', 'fsutil file setshortname p.txt SHORT.TXT',
              'fsutil hardlink create h.txt p.txt', 'cmd /c mklink l.txt p.txt', 'cmd /c mklink /j jj .',
              'cmd /c "copy /b p.txt+,, "', f'"{RV}" load .\\garbage.dll 0', 'cipher /e p.txt',
              "powershell -NoProfile -Command \"$a = Get-Acl p.txt; $a.SetAccessRuleProtection($true, $true); "
              "Set-Acl p.txt $a\""):
        same, r = compare(c, c, prepare=files, quiet=True)
        print(c[:90], "->", "same" if same else "DIFFERENT", [e["code"] for e in r if e["type"] == "end"],
              count(r, "p.txt", "h.txt", "l.txt", "/jj", "garbage"), gaps(r) or "no gap")
    d = fresh("dev")
    volume = None
    for n in range(1, 12):
        path = f"\\\\.\\HarddiskVolume{n}\\{str(d)[3:]}"
        if os.path.isdir(path):
            volume = path
            break
    print("volume by number", bool(volume))
    if volume:
        compare("by the number of the volume", f'"{RV}" touch {volume}\\n.txt 5', events=["n.txt"])
    # A usual way to clean up.
    for c in (r'cmd /c "del /q /f /s %TEMP%\* >nul 2>&1 & "{0}" touch after.txt 5 & "{0}" touch later.txt 6"',):
        d = fresh("clean")
        record = d / "x.rec"
        code, out, err, _ = launch(f'"{RUNTELL}" -o {record} -- ' + c.format(RV), d)
        r = read(record)
        print("cleaning %TEMP%: code", code, "files", sorted(x.name for x in d.iterdir()), "gaps", gaps(r) or "none")
        for e in r:
            if e["type"] in ("process", "gap", "exit") or "after" in e.get("path", "") or "later" in e.get("path", ""):
                print("     ", clean(json.dumps({k: v for k, v in e.items() if k != "t"}))[:260])
        print(clean(err)[-1500:])


def more():
    "other cases"
    def stop(_):
        for _ in range(50):
            r = subprocess.run(["sc", "query", "seclogon"], capture_output=True, text=True).stdout
            if "STOPPED" in r:
                return
            subprocess.run(["sc", "stop", "seclogon"], capture_output=True)
            time.sleep(0.2)
    subprocess.run(["sc", "config", "seclogon", "start=", "demand"], capture_output=True)
    for n in (1, 2):
        compare(f"advapi32 loaded {n} times, then a service is started", f'"{RV}" reload {n}', prepare=stop, show=True)

    for title, flags in {"DETACHED_PROCESS": 8, "CREATE_NO_WINDOW": 0x08000000}.items():
        for prefix in ("", f'"{RUNTELL}" -- '):
            d = fresh("console")
            code = launch(f'{prefix}"{RV}" console', d, flags=flags)[0]
            print(title, "with" if prefix else "without", code, (d / "console.txt").read_text().strip())

    d = fresh("low")
    shutil.copy(BIN / "v-plain.exe", d / "low.exe")
    subprocess.run(["icacls", str(d / "low.exe"), "/setintegritylevel", "low"], capture_output=True)
    subprocess.run(["icacls", str(d), "/setintegritylevel", "(OI)(CI)low"], capture_output=True)
    compare("low integrity", f'"{d}\\low.exe" touch l.txt 5', cwd=d, events=["l.txt"])
    compare("low integrity as a child", f'cmd /c ""{d}\\low.exe" touch l.txt 5"', cwd=d, events=["l.txt"])
    compare("low integrity with a child", f'"{d}\\low.exe" leak', cwd=d)

    password = "".join(random.SystemRandom().choice("abcdefghjkmnpqrstuvwxyz") for _ in range(14)) + "A1!"
    subprocess.run(["net", "user", "rvother", password, "/add", "/y"], capture_output=True)
    d = fresh("user")
    shutil.copy(RV, d / "rv.exe")
    subprocess.run(["icacls", str(d), "/grant", "*S-1-1-0:(OI)(CI)F", "/t"], capture_output=True)
    (d / "o.ps1").write_text(
        "$p = ConvertTo-SecureString $env:RV_WORD -AsPlainText -Force\n"
        "$c = New-Object System.Management.Automation.PSCredential('rvother', $p)\n"
        f"$x = Start-Process '{d}\\rv.exe' -ArgumentList 'leak' -Credential $c -WorkingDirectory '{d}' -PassThru -Wait\n"
        "\"code $($x.ExitCode)\"\n")
    compare("another user", "powershell -NoProfile -ExecutionPolicy Bypass -File o.ps1", cwd=d,
            env=dict(os.environ, RV_WORD=password), show=True, timeout=60)
    subprocess.run(["net", "user", "rvother", "/delete"], capture_output=True)

    compare("nested", f'"{RUNTELL}" -- "{RV}" touch nested.txt 5', events=["nested"])
    compare("nested, processes", f'"{RUNTELL}" -- cmd /c ""{RV}" touch nested.txt 5"', events=["nested"])
    for prefix in ("", f'"{RUNTELL}" -- '):
        code, out, err, _ = launch(r'C:\Windows\SysWOW64\cmd.exe /c ' + prefix + 'reg /?', WORK)
        code, out, err, _ = launch(r'C:\Windows\SysWOW64\cmd.exe /c ' + prefix +
                                   'powershell -NoProfile -Command [IntPtr]::Size', WORK)
        print("from a 32-bit shell,", "with" if prefix else "without", code, out)

    def project(d):
        (d / "CMakeLists.txt").write_text("cmake_minimum_required(VERSION 3.20)\nproject(x C)\n"
                                          "add_library(a STATIC a.c b.c)\nadd_executable(x main.c)\n"
                                          "target_link_libraries(x a)\n")
        (d / "a.c").write_text("int a(void) { return 1; }\n")
        (d / "b.c").write_text("int b(void) { return 2; }\n")
        (d / "main.c").write_text("int a(void); int b(void); int main(void) { return a() + b(); }\n")
    compare("cmake and msbuild", 'cmd /c "cmake -S . -B b >nul && cmake --build b --parallel >nul && b\\Debug\\x.exe"',
            prepare=project, timeout=200)
    compare("cmake --build fails", 'cmd /c "cmake -S . -B b >nul && del main.c && cmake --build b >nul"',
            prepare=project, timeout=200)


def last():
    "the end of a command while it starts another program; strict CFG; another user"
    import signal
    d = fresh("break")
    for prefix in ([], [RUNTELL, "--"], [], [RUNTELL, "--"]):
        codes = {}
        for i in range(30):
            p = subprocess.Popen(prefix + [RV, "one-by-one"], cwd=d, stdout=subprocess.DEVNULL,
                                 stderr=subprocess.DEVNULL, creationflags=subprocess.CREATE_NEW_PROCESS_GROUP)
            time.sleep(0.3 + i / 700)
            os.kill(p.pid, signal.CTRL_BREAK_EVENT)
            try:
                code = p.wait(10)
            except subprocess.TimeoutExpired:
                code = "HANG"
                p.kill()
            codes[code] = codes.get(code, 0) + 1
        print("Ctrl+Break, one thread that starts programs one by one,", "with" if prefix else "without",
              "30 runs:", codes, left_processes("rv"))
    (d / "spawn.py").write_text(
        "import os, subprocess, sys, threading, time\n"
        "def f():\n    for _ in range(100): subprocess.Popen([sys.argv[1], 'exit', '0'], stdout=sys.stdout)\n"
        "for _ in range(4): threading.Thread(target=f, daemon=True).start()\n"
        "time.sleep(float(sys.argv[2]))\nos._exit(7)\n")
    for prefix in ([], [RUNTELL, "--"]):
        hangs = 0
        for i in range(12):
            r, w = os.pipe()
            os.set_inheritable(w, True)
            p = subprocess.Popen(prefix + [sys.executable, "spawn.py", RV, str(0.05 + i / 400)], cwd=d,
                                 stdout=w, stderr=subprocess.DEVNULL)
            os.close(w)
            p.wait(20)
            import threading
            t = threading.Thread(target=lambda: [None for _ in iter(lambda: os.read(r, 4096), b"")], daemon=True)
            t.start()
            t.join(5)
            if t.is_alive():
                hangs += 1
                for _ in range(5):
                    subprocess.run(["taskkill", "/f", "/im", "rv.exe"], capture_output=True)
                t.join(5)
            print(".", end="")
        print(" the reader of a pipe,", "with" if prefix else "without", f"- in {hangs} of 12 runs no end after 5 s")

    cfg = str(ROOT / "build-cfg" / "bin" / "runtell.exe")
    if os.path.exists(cfg):
        for title, tool in (("as it is", RUNTELL), ("library built with /guard:cf", cfg)):
            code, out, err, _ = launch(f'"{tool}" -o p.rec -- "{RV}" policies', d, 100)
            print(title, [x for x in clean(out).splitlines() if "strict cfg" in x], gaps(read(d / "p.rec")))
    for i, m in enumerate(("StrictCFG", "EnforceModuleDependencySigning", "StrictHandle", "BlockDynamicCode",
                           "BlockRemoteImageLoads", "RequireInfo", "DisallowChildProcessCreation")):
        exe = f"rvn{i}.exe"
        shutil.copy(RV, d / exe)
        subprocess.run(["powershell", "-NoProfile", "-Command", f"Set-ProcessMitigation -Name {exe} -Enable {m}"],
                       capture_output=True)
        compare(m, f'"{d}\\{exe}" touch x.txt 5', timeout=8)

    password = "".join(random.SystemRandom().choice("abcdefghjkmnpqrstuvwxyz") for _ in range(14)) + "A1!"
    subprocess.run(["net", "user", "rvother", password, "/add", "/y"], capture_output=True)
    d = fresh("user")
    shutil.copy(RV, d / "rv.exe")
    subprocess.run(["icacls", str(d), "/grant", "*S-1-1-0:(OI)(CI)F", "/t"], capture_output=True)
    (d / "o.ps1").write_text(
        "$p = ConvertTo-SecureString $env:RV_WORD -AsPlainText -Force\n"
        "$c = New-Object System.Management.Automation.PSCredential('rvother', $p)\n"
        f"$x = Start-Process '{d}\\rv.exe' -ArgumentList 'leak' -Credential $c -WorkingDirectory '{d}' -PassThru\n"
        "$null = $x.Handle\nif (!$x.WaitForExit(15000)) { 'HANGS'; $x.Kill() }\n\"code $($x.ExitCode)\"\n")
    env = dict(os.environ, RV_WORD=password)
    env.pop("PSModulePath", None)
    compare("another user", "powershell -NoProfile -ExecutionPolicy Bypass -File o.ps1", cwd=d, env=env, show=True)
    subprocess.run(["net", "user", "rvother", "/delete"], capture_output=True)


ALL = [last, more, orphans, policy_gaps, exploit_protection, silent, quoting, fuzz, lookup, policies, variants, native, inside, loading, paths, disturbed, temporary, left_over,
       ending, forks, real]
if __name__ == "__main__":
    WORK = WORK / '-'.join(sys.argv[1:2])
    shutil.rmtree(WORK, ignore_errors=True)
    WORK.mkdir(parents=True)
    wanted = sys.argv[1:]
    for f in ALL:
        if not wanted or f.__name__ in wanted:
            section(f)
