#!/usr/bin/env python3
"""在真实应用里测试输入法。发版前运行，说明见 docs/release-testing.md。

  scripts/test-apps.py                          测试 build-release 里的构建，默认应用
  scripts/test-apps.py --pkg <安装包>            测试安装包里的应用
  scripts/test-apps.py --apps textedit,kitty    只测这些应用
  scripts/test-apps.py --cases SP-,WB-01        只跑这些用例（前缀匹配）
  scripts/test-apps.py --full                   每个应用都跑全部用例
  scripts/test-apps.py --list                   列出应用和用例
  scripts/test-apps.py --self-check             检查用例与文档一致，不碰系统（ctest 用）
  scripts/test-apps.py --restore                上次异常中断后，恢复已安装的输入法

只能在虚拟机或单独的 macOS 测试账户里运行：测试会反复替换正在使用的输入法，可能让日常账户里的水杉从输入法
列表消失、已打开的应用连不上输入法。测试账户要先建标记文件：touch ~/.msime-test-account

测试期间会占用键盘焦点，请不要操作电脑。脚本只驱动自己启动的应用实例，并使用临时的数据目录，
不读写真实的配置和词库；结束后恢复原来的输入法。聊天软件（微信、QQ 等）一律不测。
"""
import argparse
import http.server
import json
import os
import pathlib
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time

REPO = pathlib.Path(__file__).resolve().parent.parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(REPO / 'macos/tests/app'))
from cases import CASES  # noqa: E402

BUILD = pathlib.Path(os.environ.get('BUILD_DIR', REPO / 'build-release')).resolve()
DRIVER = BUILD / 'bin/app_test_driver'
INSTALLED = pathlib.Path.home() / 'Library/Input Methods/msime-macos.app'
SOURCE = 'com.metasequoiaime.inputmethod.MetasequoiaIME.Chinese'
ABC = 'com.apple.keylayout.ABC'
LSREGISTER = ('/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/'
              'lsregister')
IME_PATTERN = '/msime-macos.app/Contents/MacOS/msime-macos$'
DOC = REPO / 'docs/release-testing.md'
TEST_ACCOUNT = pathlib.Path.home() / '.msime-test-account'
FOCUS_CASES = {'FO-01': '两个应用间切换，未选的拼音不串到另一个应用', 'FO-02': '中英文状态按应用记忆'}
WINDOW_CASE = ('WN-01', '候选窗出现在应用窗口附近，取消后消失')

# 与出厂配置不同的地方：关掉联网和会改变候选顺序的功能，让结果可重复。
BASELINE = {
    'general.cloud_candidates': False, 'general.floating_toolbar': False, 'frequency_adjustment.mode': 'disabled',
    'frequency_adjustment.japanese_mode': 'disabled', 'input.enter_learns_english_word': False,
}


class Blocked(Exception):
    """环境问题（应用没启动、焦点被抢走），不能算输入法的错。"""


def driver(*args, check=True):
    result = subprocess.run([DRIVER, *map(str, args)], capture_output=True, text=True, timeout=60)
    if check and result.returncode:
        raise Blocked(result.stderr.strip() or f'driver {args[0]} 失败')
    return result.stdout


def wait_until(condition, seconds, step=0.05):
    end = time.monotonic() + seconds
    while True:
        value = condition()
        if value or time.monotonic() > end:
            return value
        time.sleep(step)


def pids(pattern):
    out = subprocess.run(['pgrep', '-U', str(os.getuid()), '-f', pattern], capture_output=True, text=True).stdout
    return {int(pid) for pid in out.split()}


def set_config(text, values):
    """只替换已有的键；键不存在说明配置改名了，直接报错。"""
    for name, value in values.items():
        section, key = name.split('.')
        literal = json.dumps(value) if isinstance(value, (bool, int, float)) else json.dumps(value, ensure_ascii=False)
        pattern = re.compile(r'(^\[%s\]\n(?:(?!\[).*\n)*?%s\s*=\s*)("[^"\n]*"|[^\s#]+)' % (section, key), re.M)
        text, count = pattern.subn(lambda m: m.group(1) + literal, text, count=1)
        if count != 1:
            raise SystemExit(f'出厂配置里没有 {name}')
    return text


# ---------------------------------------------------------------- 应用

class Host:
    name = title = ''
    app = ''
    process = None
    pid = None

    def __init__(self, work):
        self.dir = work / self.name
        self.dir.mkdir()

    @classmethod
    def available(cls):
        return pathlib.Path(cls.app).is_dir()

    @classmethod
    def version(cls):
        out = subprocess.run(['plutil', '-extract', 'CFBundleShortVersionString', 'raw', cls.app + '/Contents/Info.plist'],
                             capture_output=True, text=True)
        return out.stdout.strip() if out.returncode == 0 else '?'

    def spawn(self, *args):
        """直接启动可执行文件，总是新实例，不影响已经打开的同名应用。"""
        info = subprocess.run(['plutil', '-extract', 'CFBundleExecutable', 'raw', self.app + '/Contents/Info.plist'],
                              capture_output=True, text=True, check=True).stdout.strip()
        env = {k: v for k, v in os.environ.items() if not k.startswith(('ELECTRON_', 'VSCODE_', 'KITTY_'))}
        self.process = subprocess.Popen([f'{self.app}/Contents/MacOS/{info}', *map(str, args)], env=env, cwd=self.dir,
                                        stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                        start_new_session=True)
        self.pid = self.process.pid

    def open_new(self, *args):
        executable = self.app + '/Contents/MacOS/'
        before = pids(executable)
        subprocess.run(['open', '-n', '-F', '-a', self.app, *map(str, args)], check=True, cwd=self.dir)
        new = wait_until(lambda: pids(executable) - before, 10)
        if not new:
            raise Blocked(f'{self.title} 没有启动')
        self.pid = max(new)

    def ready(self):
        if not wait_until(lambda: driver('windows', self.pid), 20):
            raise Blocked(f'{self.title} 没有出现窗口')

    def focus(self):
        driver('activate', self.pid)

    def keys(self, text, interval=25):
        for index, part in enumerate(text.split('<wait>')):
            if index:
                time.sleep(0.35)
            if part:
                driver('keys', self.pid, part, interval)

    def finish(self):
        """读取结果之前要做的事，终端需要回车把这一行交出来。"""

    def close(self):
        if self.pid is None:
            return
        try:
            if self.process:
                os.killpg(self.pid, signal.SIGTERM)
                try:
                    self.process.wait(5)
                except subprocess.TimeoutExpired:
                    os.killpg(self.pid, signal.SIGKILL)
                    self.process.wait(5)
            else:
                os.kill(self.pid, signal.SIGKILL)
        except (ProcessLookupError, PermissionError):  # 已经退出；macOS 对僵尸进程组返回 EPERM
            pass


class TextEdit(Host):
    name, title, app = 'textedit', '文本编辑', '/System/Applications/TextEdit.app'

    def start(self):
        path = self.dir / 'test.txt'
        path.write_text('')
        self.open_new(path)
        self.ready()

    def clear(self):
        self.keys('<esc><cmd+a><backspace>')
        if not wait_until(lambda: self.read() == '', 2):
            raise Blocked('清空文本失败')

    def read(self):
        return driver('text', self.pid)


class Web(Host):
    PAGE = '''<!doctype html><meta charset=utf-8><title>msime test</title>
<textarea id=t autofocus spellcheck=false style="font:20px sans-serif;width:90%;height:300px"></textarea><script>
let seen='',t=document.getElementById('t');async function tick(){try{let r=await fetch('/',{method:'POST',
body:JSON.stringify([seen,document.hasFocus()&&document.activeElement===t,t.value])});let n=await r.text();
if(n!==seen){t.value='';t.focus();seen=n}}catch(e){}setTimeout(tick,30)}tick()</script>'''

    def start(self):
        host = self
        self.token, self.state = '1', ('', False, '')

        class Handler(http.server.BaseHTTPRequestHandler):
            def reply(self, body, kind):
                self.send_response(200)
                self.send_header('Content-Type', kind)
                self.send_header('Content-Length', str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def do_GET(self):
                self.reply(host.PAGE.encode(), 'text/html; charset=utf-8')

            def do_POST(self):
                host.state = tuple(json.loads(self.rfile.read(int(self.headers['Content-Length']))))
                self.reply(host.token.encode(), 'text/plain')

            def log_message(self, *args):
                pass

        self.server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.launch(f'http://127.0.0.1:{self.server.server_port}/')
        self.ready()
        if not wait_until(lambda: self.state[0], 20):
            raise Blocked('测试网页没有加载')

    def clear(self):
        self.keys('<esc>')
        self.token = str(int(self.token) + 1)
        if not wait_until(lambda: self.state[0] == self.token and self.state[2] == '' and self.state[1], 3):
            raise Blocked('测试网页没有焦点')

    def read(self):
        return self.state[2]

    def close(self):
        super().close()
        if hasattr(self, 'server'):
            self.server.shutdown()


class Chrome(Web):
    name, title, app = 'chrome', 'Chrome', '/Applications/Google Chrome.app'

    def launch(self, url):
        self.spawn(f'--user-data-dir={self.dir}/profile', '--no-first-run', '--no-default-browser-check', '--disable-sync',
                   '--no-proxy-server', '--use-mock-keychain', '--new-window', url)


class Edge(Chrome):
    name, title, app = 'edge', 'Edge', '/Applications/Microsoft Edge.app'


class Firefox(Web):
    name, title, app = 'firefox', 'Firefox', '/Applications/Firefox.app'

    def launch(self, url):
        profile = self.dir / 'profile'
        profile.mkdir()
        (profile / 'user.js').write_text(''.join(f'user_pref({json.dumps(k)}, {json.dumps(v)});\n' for k, v in {
            'browser.aboutwelcome.enabled': False, 'browser.shell.checkDefaultBrowser': False, 'network.proxy.type': 0,
            'datareporting.policy.dataSubmissionEnabled': False, 'termsofuse.bypassNotification': True,
            'startup.homepage_welcome_url': '', 'browser.startup.homepage_override.mstone': 'ignore'}.items()))
        self.spawn('-no-remote', '-profile', profile, url)


class Terminal(Host):
    """终端里跑 cat，按行读回。"""

    def script(self):
        self.out = self.dir / 'out.txt'
        self.out.write_text('')
        path = self.dir / 'run.command'
        path.write_text(f'#!/bin/sh\nstty iutf8\nexec cat > "{self.out}"\n')
        path.chmod(0o755)
        self.lines = 0
        return path

    def clear(self):
        self.keys('<esc><ctrl+u><enter>')
        time.sleep(0.15)
        self.lines = len(self.out.read_text().split('\n')) - 1

    def finish(self):
        time.sleep(0.3)
        self.keys('<enter>')

    def read(self):
        return '\n'.join(self.out.read_text(errors='replace').split('\n')[self.lines:-1])


class Kitty(Terminal):
    name, title, app = 'kitty', 'kitty', '/Applications/kitty.app'

    def start(self):
        self.spawn('--config', 'NONE', '-o', 'confirm_os_window_close=0', '/bin/sh', self.script())
        self.ready()


class Ghostty(Terminal):
    name, title, app = 'ghostty', 'Ghostty', '/Applications/Ghostty.app'

    def start(self):
        # Ghostty 不允许从命令行直接启动
        self.open_new('--args', '--config-default-files=false', '--confirm-close-surface=false',
                      '--quit-after-last-window-closed=true', '--window-save-state=never', '-e', self.script())
        self.ready()


class AppleTerminal(Terminal):
    name, title, app = 'terminal', '终端', '/System/Applications/Utilities/Terminal.app'

    def start(self):
        self.open_new(self.script())
        self.ready()


class VSCode(Host):
    name, title, app = 'vscode', 'VS Code', '/Applications/Visual Studio Code.app'

    def start(self):
        settings = self.dir / 'data/User/settings.json'
        settings.parent.mkdir(parents=True)
        settings.write_text(json.dumps({
            'files.autoSave': 'afterDelay', 'files.autoSaveDelay': 50, 'editor.autoClosingBrackets': 'never',
            'editor.autoClosingQuotes': 'never', 'editor.quickSuggestions': False, 'editor.wordBasedSuggestions': 'off',
            'editor.unicodeHighlight.ambiguousCharacters': False, 'security.workspace.trust.enabled': False,
            'workbench.startupEditor': 'none', 'update.mode': 'none', 'telemetry.telemetryLevel': 'off',
            'chat.disableAIFeatures': True, 'http.proxySupport': 'off'}))
        self.file = self.dir / 'test.txt'
        self.file.write_text('')
        self.spawn(f'--user-data-dir={self.dir}/data', f'--extensions-dir={self.dir}/extensions', '--disable-extensions',
                   '--skip-welcome', '--skip-release-notes', '--use-inmemory-secretstorage', self.file)
        self.ready()
        time.sleep(4)

    def clear(self):
        self.keys('<esc><cmd+a><backspace>')
        if not wait_until(lambda: self.read() == '', 3):
            raise Blocked('清空文本失败')

    def read(self):
        return self.file.read_text()


HOSTS = {host.name: host for host in (TextEdit, Chrome, Kitty, VSCode, Edge, Firefox, Ghostty, AppleTerminal)}


# ---------------------------------------------------------------- 输入法

class InputMethod:
    """把正在用的输入法换成待测的一份，数据目录是临时的；restore() 换回来。"""

    def __init__(self, app, work):
        self.app, self.data, self.current = app, work / 'data', None
        self.data.mkdir()
        # 五笔、英文、日语、注音不随包，用例要用到，按已下载处理。
        subprocess.run(['/usr/bin/python3', '-I', REPO / 'scripts/build-dictionary-packs.py', 'full',
                        BUILD / 'factory-dictionaries', self.data], check=True)
        self.source = driver('source').strip()
        self.front = driver('front').split()[0]
        self.log = work / 'logs'
        self.log.mkdir()

    def start(self):
        driver('source', ABC)
        stop_ime()
        self.port = f'com.metasequoiaime.app-test.{os.getpid()}'
        env = {'DATA_DIR': self.data, 'CONFIG_DIR': self.data, 'LOG_DIR': self.log,
               'AUX_PORT_NAME': self.port}
        args = [part for key, value in env.items() for part in ('--env', f'METASEQUOIA_IME_{key}={value}')]
        subprocess.run(['open', '-n', '-g', *args, self.app], check=True)
        config = self.data / 'config.toml'
        if not wait_until(lambda: config.exists() and pids(IME_PATTERN), 60):
            raise SystemExit('待测的输入法没有启动')
        self.pid = next(iter(pids(IME_PATTERN)))
        size = None
        while size != (size := sum(f.stat().st_size for f in self.data.glob('*.db'))):
            time.sleep(1.5)
        self.factory = config.read_text()
        self.configure({})
        time.sleep(2)
        driver('source', SOURCE)

    def configure(self, values):
        values = {**BASELINE, **values}
        if values == self.current:
            return
        temporary = self.data / 'config.toml.tmp'
        temporary.write_text(set_config(self.factory, values))
        temporary.replace(self.data / 'config.toml')
        scheme = lambda v: {k: x for k, x in (v or {}).items() if 'scheme' in k}
        # 与设置界面一样：写完文件再发通知，标点、翻页键这些推送给前端的开关才会生效。
        if self.current is None or scheme(values) != scheme(self.current):
            driver('notify', self.port, 'InputSchemeChanged')
        driver('notify', self.port, 'ConfigChanged')
        self.current = values
        time.sleep(1.5)

    def check(self):
        if pids(IME_PATTERN) != {self.pid}:
            raise SystemExit('待测的输入法已退出或被替换，后面的结果不可信，停止测试')

    def windows(self):
        rows = (list(map(int, line.split())) for line in driver('windows', self.pid).splitlines())
        return [row for row in rows if row[1] > 0 and row[4] > 40 and row[5] > 20]

    def restore(self):
        restore(self.source)
        driver('activate', self.front, check=False)


def stop_ime():
    for pid in pids(IME_PATTERN):
        os.kill(pid, signal.SIGTERM)
    if not wait_until(lambda: not pids(IME_PATTERN), 8):
        for pid in pids(IME_PATTERN):
            os.kill(pid, signal.SIGKILL)


def unregister_copies():
    """注销测试副本。同 ID 的失效登记留着，系统会把输入法解析到已删除的路径，地球键的列表里也会少掉水杉。"""
    dump = subprocess.run([LSREGISTER, '-dump'], capture_output=True, text=True, errors='replace').stdout
    for path in set(re.findall(r'^path: +(/\S*/msime-app-test-\S+?/msime-macos\.app) ', dump, re.M)):
        subprocess.run([LSREGISTER, '-u', path], capture_output=True)


def restore(source=SOURCE):
    driver('source', ABC, check=False)
    stop_ime()
    unregister_copies()
    if INSTALLED.is_dir():
        subprocess.run([LSREGISTER, '-f', INSTALLED], capture_output=True)
        driver('refresh', SOURCE.rsplit('.', 1)[0], check=False)
        subprocess.run(['open', '-g', INSTALLED], check=False)
        wait_until(lambda: pids(IME_PATTERN), 10)
        time.sleep(1)
    driver('source', source, check=False)


def prepare_app(args, work):
    """系统不接受临时签名的输入法，本机构建复制一份再用开发者证书签名。"""
    if args.pkg:
        subprocess.run(['pkgutil', '--expand-full', args.pkg, work / 'pkg'], check=True)
        app = next((work / 'pkg').glob('**/msime-macos.app'), None)
        if app is None:
            raise SystemExit('安装包里没有 msime-macos.app')
    else:
        app = BUILD / 'app/msime-macos.app'
        if not (app / 'Contents/Resources/dictionaries').is_dir():
            raise SystemExit('构建里没有词库，请先运行 BUILD_TESTS=1 BUNDLE_DICTIONARIES=1 scripts/build.sh')
        copy = work / 'app/msime-macos.app'
        copy.parent.mkdir()
        subprocess.run(['cp', '-Rc', app, copy], check=True)
        app = copy
    info = subprocess.run(['codesign', '-dv', app], capture_output=True, text=True).stderr
    if 'Signature=adhoc' in info:
        identities = subprocess.run(['security', 'find-identity', '-v', '-p', 'codesigning'], capture_output=True, text=True).stdout
        found = re.search(r'([0-9A-F]{40}) "(?:Apple Development|Developer ID Application):', identities)
        identity = os.environ.get('SIGN_IDENTITY') or (found and found.group(1))
        if not identity:
            raise SystemExit('钥匙串里没有可用的签名证书，系统不会接受临时签名的输入法')
        subprocess.run(['codesign', '--force', '--deep', '--timestamp=none', '--sign', identity, app], check=True, capture_output=True)
    return app


# ---------------------------------------------------------------- 执行

def matches(expect, text):
    return bool(expect.fullmatch(text)) if hasattr(expect, 'fullmatch') else text == expect


def show(expect):
    return f'/{expect.pattern}/' if hasattr(expect, 'pattern') else expect


def attempt(host, case):
    """焦点被抢走时从头再打，最多三次。"""
    for left in (2, 1, 0):
        try:
            return type_once(host, case)
        except Blocked:
            if not left:
                raise
            time.sleep(1.5)


def type_once(host, case):
    host.focus()
    host.clear()
    host.keys(case.keys)
    host.finish()
    wait_until(lambda: matches(case.expect, host.read()), 1.5)
    time.sleep(0.1)  # 多上屏的内容会晚一点到
    return host.read()


def run_case(host, ime, case):
    ime.configure(case.config)
    text = attempt(host, case)
    if matches(case.expect, text):
        return 'PASS', text
    again = attempt(host, case)
    # 第二次才对的不算通过：偶发问题要写进报告。
    return ('FLAKY' if matches(case.expect, again) else 'FAIL'), text


def run_window_case(host, ime, output):
    ime.configure({})
    host.focus()
    host.clear()
    host.keys('nihao')
    shown = wait_until(ime.windows, 2)
    if not shown:
        return 'FAIL', '没有候选窗'
    number, _, x, y, width, height = shown[0]
    driver('shot', number, output / f'candidate-{host.name}.png')
    frames = [list(map(int, line.split())) for line in driver('windows', host.pid).splitlines()]
    near = any(x < fx + fw + 60 and x + width > fx - 60 and y < fy + fh + 60 and y + height > fy - 60
               for _, layer, fx, fy, fw, fh in frames if layer == 0)
    host.keys('<esc>')
    gone = wait_until(lambda: not ime.windows(), 2)
    detail = f'位置 {x},{y} 大小 {width}x{height}'
    return ('PASS' if near and gone else 'FAIL'), detail + ('' if near else '，离应用窗口太远') + ('' if gone else '，取消后没有消失')


def run_focus_cases(first, second, ime):
    ime.configure({})
    for host in (first, second):
        host.focus()
        host.clear()
    first.focus()
    first.keys('nihao<wait>')
    second.focus()
    second.keys('zhongguo<wait><space>')
    second.finish()
    wait_until(lambda: second.read() == '中国', 1.5)
    text = second.read()
    yield 'FO-01', 'PASS' if text == '中国' else 'FAIL', text

    for host in (first, second):
        host.focus()
        host.clear()
    first.focus()
    first.keys('<shift>')
    second.focus()
    second.keys('<wait>nihao<wait><space>')
    second.finish()
    first.focus()
    first.keys('<wait>abc')
    first.finish()
    wait_until(lambda: second.read() == '你好' and first.read() == 'abc', 1.5)
    text = f'{first.read()} / {second.read()}'
    first.keys('<shift>')
    yield 'FO-02', 'PASS' if text == 'abc / 你好' else 'FAIL', text


def write_report(output, results, app, hosts):
    count = {status: sum(r['status'] == status for r in results) for status in ('PASS', 'FAIL', 'FLAKY', 'BLOCKED')}
    commit = subprocess.run(['git', '-C', REPO, 'describe', '--always', '--dirty'], capture_output=True, text=True).stdout.strip()
    version = subprocess.run(['plutil', '-extract', 'CFBundleShortVersionString', 'raw', app / 'Contents/Info.plist'],
                             capture_output=True, text=True).stdout.strip()
    system = subprocess.run(['sw_vers', '-productVersion'], capture_output=True, text=True).stdout.strip()
    lines = ['# 真实应用测试结果', '', f'- 时间：{time.strftime("%Y-%m-%d %H:%M")}', f'- 输入法：{version}（仓库 {commit}）',
             f'- 系统：macOS {system}', '- 应用：' + '，'.join(f'{h.title} {h.version()}' for h in hosts),
             '- 合计：' + '，'.join(f'{k} {v}' for k, v in count.items()), '',
             '| 应用 | 编号 | 用例 | 结果 | 期望 | 实际 |', '|---|---|---|---|---|---|']
    clean = lambda text: str(text).replace('|', '\\|').replace('\n', '⏎')
    order = {'FAIL': 0, 'FLAKY': 1, 'BLOCKED': 2, 'PASS': 3}
    lines += [f"| {r['host']} | {r['id']} | {clean(r['title'])} | {r['status']} | {clean(r['expect'])} | {clean(r['actual'])} |"
              for r in sorted(results, key=lambda r: order[r['status']])]
    (output / 'report.md').write_text('\n'.join(lines) + '\n')
    (output / 'report.json').write_text(json.dumps(results, ensure_ascii=False, indent=1))
    return count


def require_test_account():
    """虚拟机，或有标记文件的账户才能测；没有跳过的参数。"""
    vm = subprocess.run(['sysctl', '-n', 'kern.hv_vmm_present'], capture_output=True, text=True).stdout.strip() == '1'
    if not vm and not TEST_ACCOUNT.is_file():
        raise SystemExit('拒绝运行：测试会反复替换正在使用的输入法，可能弄坏这个账户的输入法。\n'
                         f'请在虚拟机或单独的 macOS 测试账户里运行；测试账户先执行 touch {TEST_ACCOUNT}\n'
                         '不要在日常使用的账户里建这个文件。')


def self_check():
    ids = [case.id for case in CASES] + [*FOCUS_CASES, WINDOW_CASE[0]]
    problems = [f'编号重复：{i}' for i in sorted({i for i in ids if ids.count(i) > 1})]
    documented = set(re.findall(r'^\| ([A-Z]{2}-\d{2}) \| 自动', DOC.read_text(), re.M))
    problems += [f'文档缺少自动用例 {i}' for i in sorted(set(ids) - documented)]
    problems += [f'文档里的自动用例 {i} 没有实现' for i in sorted(documented - set(ids))]
    everything = re.findall(r'^\| ([A-Z]{2}-\d{2}) \|', DOC.read_text(), re.M)
    problems += [f'文档编号重复：{i}' for i in sorted({i for i in everything if everything.count(i) > 1})]
    factory = (REPO / 'resources/default_config/config.default.toml').read_text()
    for case in CASES:
        set_config(factory, {**BASELINE, **case.config})
    print('\n'.join(problems) or f'{len(ids)} 个自动用例与文档一致')
    return 1 if problems else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--pkg')
    parser.add_argument('--apps', default=','.join(HOSTS))
    parser.add_argument('--cases', default='')
    for flag in ('--full', '--list', '--self-check', '--restore'):
        parser.add_argument(flag, action='store_true')
    args = parser.parse_args()
    if args.self_check:
        return self_check()
    if args.list:
        print('应用：' + '，'.join(f'{h.name}（{h.title}）' for h in HOSTS.values()))
        for case in CASES:
            print(case.id, '每个应用' if case.core else '首个应用', case.title, sep='\t')
        return 0
    if not args.restore:
        require_test_account()
    if not DRIVER.exists():
        raise SystemExit('缺少 app_test_driver，请先运行 BUILD_TESTS=1 BUNDLE_DICTIONARIES=1 scripts/build.sh')
    if args.restore:
        restore()
        return 0
    try:
        permissions = driver('check')
    except Blocked:
        raise SystemExit('运行脚本的终端没有「辅助功能」权限：系统设置 → 隐私与安全性 → 辅助功能')
    if driver('front').split()[1] == 'com.apple.loginwindow':
        raise SystemExit('屏幕已锁定，解锁后再测')
    subprocess.Popen(['caffeinate', '-d', '-i', '-w', str(os.getpid())])  # 测试期间不熄屏、不自动锁屏
    if 'screen=1' not in permissions:
        print('提示：终端没有「录屏」权限，候选窗截图会是空的')
    unknown = set(args.apps.split(',')) - set(HOSTS)
    if unknown:
        raise SystemExit(f'不认识的应用：{unknown}')
    chosen = [HOSTS[name] for name in args.apps.split(',') if HOSTS[name].available()]
    prefixes = tuple(filter(None, args.cases.split(',')))
    selected = [case for case in CASES if not prefixes or case.id.startswith(prefixes)]
    if not chosen:
        raise SystemExit('没有可测的应用')

    output = BUILD / 'app-test' / time.strftime('%Y%m%d-%H%M%S')
    output.mkdir(parents=True)
    work = pathlib.Path(tempfile.mkdtemp(prefix='msime-app-test-', dir='/tmp')).resolve()
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))
    results, hosts, ime = [], [], None

    def record(host, id, title, status, expect, actual):
        results.append(dict(host=host, id=id, title=title, status=status, expect=show(expect), actual=actual))
        print(f'{status:8}{host:10}{id}  {title}' + ('' if status == 'PASS' else f'  期望 {show(expect)!r} 实际 {actual!r}'), flush=True)

    try:
        app = prepare_app(args, work)
        ime = InputMethod(app, work)
        ime.start()
        for kind in chosen:
            host = kind(work)
            cases = [c for c in selected if (args.full or c.core or kind is chosen[0]) and host.name not in c.skip]
            cases.sort(key=lambda c: json.dumps(c.config, sort_keys=True))  # 相同配置的放在一起，少等几次重新加载
            try:
                hosts.append(host)
                host.start()
                host.focus()
                time.sleep(0.5)
            except Blocked as error:
                record(host.title, '-', '启动', 'BLOCKED', '', str(error))
                host.close()
                hosts.remove(host)
                continue
            if not prefixes or WINDOW_CASE[0].startswith(prefixes):
                try:
                    record(host.title, *WINDOW_CASE, *[(s, '', a) for s, a in [run_window_case(host, ime, output)]][0])
                except Blocked as error:
                    record(host.title, *WINDOW_CASE, 'BLOCKED', '', str(error))
            for case in cases:
                ime.check()
                try:
                    status, text = run_case(host, ime, case)
                except Blocked as error:
                    status, text = 'BLOCKED', str(error)
                record(host.title, case.id, case.title, status, case.expect, text)
            if len(hosts) > 2:
                hosts.pop(1).close()  # 只留第一个应用给焦点切换用例，其余测完就关
        if len(hosts) > 1 and (not prefixes or 'FO-01'.startswith(prefixes)):
            try:
                for id, status, text in run_focus_cases(hosts[0], hosts[1], ime):
                    record(f'{hosts[0].title}+{hosts[1].title}', id, FOCUS_CASES[id], status, '', text)
            except Blocked as error:
                record('焦点切换', 'FO-01', FOCUS_CASES['FO-01'], 'BLOCKED', '', str(error))
    finally:
        signal.signal(signal.SIGINT, signal.SIG_IGN)
        try:
            for host in hosts:
                host.close()
        finally:
            if ime:
                ime.restore()
        if results:
            count = write_report(output, results, app, chosen)
            print(f'\n{count}\n报告：{output}/report.md')
        shutil.rmtree(work, ignore_errors=True)
    return 0 if all(r['status'] == 'PASS' for r in results) else 1


if __name__ == '__main__':
    sys.exit(main())
