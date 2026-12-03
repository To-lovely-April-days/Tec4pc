#!/usr/bin/env python3
# 使用教程动画：把 ui/design 里现成的设计稿拼成一个会自己演示的网页。
#   python3 ui/tutorial/build.py            → 生成 ui/tutorial/*.html（每个教程一个文件，双击就能看）
#
# 为什么直接用设计稿：设计稿本身就是网页，而且每个元素都带着名字（data-id），界面程序也是从它翻出来的。
# 教程拿它当画面，界面改了重新生成一遍教程就跟着变，不用另外维护一套截图。
#
# 一个教程 = 用到的几张设计稿 + 一段脚本（TUTORIALS 里的 js）。脚本里只写「点哪个、输什么、说明写什么」，
# 手指怎么移、怎么分步、播放暂停这些都在下面的 PLAYER 里，所有教程共用。
import re, pathlib

HERE = pathlib.Path(__file__).resolve().parent
DESIGN = HERE.parent / 'design'


# 现场照片（ui/tutorial/photos/，已经裁成 1280×720）。接线这类屏幕之外的操作，直接在照片上圈、标。
# 每张照片上要指给人看的地方：名字 → (左, 上, 宽, 高)，是照片上的像素位置；教程脚本里按名字去圈它
PHOTOS = {
    'P_usb': ('usb.jpg', {'usb.port': (640, 120, 140, 120), 'usb.cable': (650, 215, 150, 330), 'pw.plug': (735, 385, 140, 100), 'pw.bead': (1010, 285, 120, 80)}),
    'P_apart': ('power_apart.jpg', {'pw.plug': (535, 280, 130, 190), 'pw.jack': (745, 375, 110, 110), 'pw.bead': (735, 135, 100, 80)}),
    'P_joined': ('power_joined.jpg', {'pw.join': (400, 520, 160, 130), 'pw.bead': (170, 95, 140, 95)}),
}


def screen(name):
    """一整块 1280×720 的画面：设计稿里的（<x-dc> 里除去 helmet 和注释剩下的那个 div），或者一张照片。"""
    if name in PHOTOS:
        import base64
        f, spots = PHOTOS[name]
        b64 = base64.b64encode((HERE / 'photos' / f).read_bytes()).decode()
        marks = ''.join(f'<div data-id="{k}" style="position:absolute;left:{x}px;top:{y}px;width:{w}px;height:{h}px"></div>' for k, (x, y, w, h) in spots.items())
        return f'<div style="position:relative;width:1280px;height:720px;overflow:hidden;background:#111"><img alt="" src="data:image/jpeg;base64,{b64}" style="display:block;width:1280px;height:720px">{marks}</div>'
    s = (DESIGN / f'{name}.dc.html').read_text(encoding='utf-8')
    body = s[s.index('<x-dc>') + 6:s.index('</x-dc>')]
    body = re.sub(r'<!--.*?-->', '', body, flags=re.S)
    body = re.sub(r'<helmet>.*?</helmet>', '', body, flags=re.S)
    # 设计稿里总览、控温这几页的釜是不带桨的：桨在程序里是另外一层贴图（要转）。教程是静止画面，没有那一层，
    # 釜里就只剩一根光杆，所以换成登录页那张带桨的（同一个脚本 ui/tools/make_fx.py 画出来的，别的都一样）
    body = re.sub(r'<img alt="反应釜[^"]*"[^>]*>', lambda m: re.sub(r'src="data:image/[^"]+"', 'src="' + vessel_with_impeller() + '"', m.group(0)), body)
    return body.strip()


def vessel_with_impeller():
    s = (DESIGN / 'Login.dc.html').read_text(encoding='utf-8')
    tag = next(t for t in re.findall(r'<img alt="反应釜[^"]*"[^>]*>', s) if 'data-id="lg.v1"' in t)
    return re.search(r'src="(data:image/[^"]+)"', tag).group(1)


# 左边列出来的全部功能点（每个教程页上都是这一份）。file 空着 = 还没做，先占个位置
TOPICS = [('接线', '接线.html'), ('登录', '登录.html'), ('控温', '控温.html'), ('搅拌与照明', '搅拌与照明.html'), ('任务序列', '任务序列.html'), ('趋势曲线', '趋势曲线.html'),
          ('安全与报警', '安全与报警.html'), ('数据导出', '数据导出.html')]

TUTORIALS = {
    'login': {
        'file': '登录.html',
        'title': '登录',
        'screens': ['Login', 'TextDlg', 'Main'],
        'js': r'''
const T = {
  title: '登录',
  // 画面的初始样子
  init: { screen: 'Login', acc: '', pw: '', kb: null },
  steps: [
    { name: '打开登录页', say: '开机后先看到登录页。左边两台釜的温度不登录也能看；要操作，先在右边登录。', at: ['Login', 'lg.title', 'left'], doc: { spot: null },
      run: async p => { await p.point('Login', 'lg.title', 900); await p.wait(1800); } },
    { name: '点「账号」', say: '点「账号」这一格，屏上会弹出键盘。', at: ['Login', 'lg.acc.box', 'left'],
      run: async p => { await p.tap('Login', 'lg.acc.box'); p.set({ kb: { title: '账号', text: '', mask: false, max: 20 } }); await p.wait(500); },
      end: s => { s.kb = { title: '账号', text: '', mask: false, max: 20 }; } },
    { name: '输入账号', say: '输入账号名，点「确定」。', at: ['TextDlg', 'tk.title', 'top'], doc: { set: { kb: { title: '账号', text: 'admin', mask: false, max: 20 } }, spot: ['TextDlg', 'tk.k.3.5'] },
      run: async p => { await p.wait(500); await p.type('admin'); await p.wait(300); await p.tap('TextDlg', 'tk.k.3.5'); p.set({ acc: 'admin', kb: null }); await p.wait(500); },
      end: s => { s.acc = 'admin'; s.kb = null; } },
    { name: '点「密码」', say: '再点「密码」这一格。', at: ['Login', 'lg.pw.box', 'left'],
      run: async p => { await p.tap('Login', 'lg.pw.box'); p.set({ kb: { title: '密码', text: '', mask: true, max: 32 } }); await p.wait(500); },
      end: s => { s.kb = { title: '密码', text: '', mask: true, max: 32 }; } },
    { name: '输入密码', say: '输入密码，点「确定」。屏上只显示圆点，旁边的人看不到。', at: ['TextDlg', 'tk.title', 'top'], doc: { set: { kb: { title: '密码', text: 'htlabx', mask: true, max: 32 } }, spot: ['TextDlg', 'tk.k.3.5'] },
      run: async p => { await p.wait(500); await p.type('htlabx'); await p.wait(300); await p.tap('TextDlg', 'tk.k.3.5'); p.set({ pw: '●●●●●●', kb: null }); await p.wait(500); },
      end: s => { s.pw = '●●●●●●'; s.kb = null; } },
    { name: '点「登录」', say: '账号和密码都填好了，点「登录」。', at: ['Login', 'lg.go', 'left'],
      run: async p => { await p.tap('Login', 'lg.go'); p.set({ screen: 'Main' }); await p.wait(400); },
      end: s => { s.screen = 'Main'; } },
    { name: '登录完成', say: '进入总览页。右上角是当前登录的人，之后的每一步操作都记在这个账号名下。', at: ['Main', 'top.user', 'bottom'],
      run: async p => { await p.point('Main', 'top.user', 900); await p.wait(3200); } },
  ],
  // 按状态把画面摆出来（跳到任意一步、每次状态变了都走这里）
  render(s, q) {
    q.show('Login', s.screen === 'Login'); q.show('Main', s.screen === 'Main'); q.show('TextDlg', !!s.kb);
    q.text('Login', 'lg.acc', s.acc || '点这里输入账号', s.acc ? '#1F2A35' : '#A9B4C0');
    q.text('Login', 'lg.pw', s.pw || '点这里输入密码', s.pw ? '#1F2A35' : '#A9B4C0');
    q.text('Main', 'top.user', 'admin');
    q.css('Login', 'lg.note', { fontSize: '12.5px' });      // 这句话在设计稿里正好顶满一行，画面放大以后字宽差一点就出框
    // 两张设计稿里的示例数不是同一组（登录页 43.2 ℃、总览 60.0 ℃）：登录前后是同一台设备，
    // 把登录页上的数对到总览页那一组，不然一登录温度、方案名全变了
    const same = { 'top.ch1.temp': '60.0', 'top.ch2.temp': '25.1',
      'lg.c1.name': '结晶工艺-0824', 'lg.c1.mode': '程序模式 · 步骤 3 / 5', 'lg.c1.temp': '60.0', 'lg.c1.sp': '60.0', 'lg.c1.tj': '63.4', 'lg.c1.ph': '4.62', 'lg.c1.rpm': '300',
      'lg.c2.name': '低温筛选-B3', 'lg.c2.mode': '手动模式 · 夹套控温 Tj', 'lg.c2.temp': '25.3', 'lg.c2.sp': '25.0', 'lg.c2.state': '待机', 'lg.c2.tj': '25.1', 'lg.c2.ph': '6.98', 'lg.c2.rpm': '0' };
    for (const id in same) q.text('Login', id, same[id]);
    q.bg('Login', 'lg.c2.sdot', '#A9B4C0'); q.bg('Login', 'lg.c2.dot', '#A9B4C0');
    q.swap('Login', 'top.ch1.state', '4 / 6', '3 / 5'); q.swap('Login', 'top.ch2.state', '控温中', '待机'); q.bg('Login', 'top.ch2.dot', '#A9B4C0');
    q.text('Main', 'top.clock', '14:22'); q.text('Main', 'top.date', '2026.12.02');
    if (s.kb) {
      // 输账号密码时键盘是「英文」状态：不出拼音和候选字
      const n = [...s.kb.text].length;
      q.text('TextDlg', 'tk.title', s.kb.title);
      q.text('TextDlg', 'tk.text', (s.kb.mask ? '●'.repeat(n) : s.kb.text) + '▏');
      q.text('TextDlg', 'tk.count', n + ' / ' + s.kb.max);
      q.text('TextDlg', 'tk.py', '');
      for (let i = 0; i < 8; i++) q.vis('TextDlg', 'tk.c.' + i, false);
      q.vis('TextDlg', 'tk.cprev', false); q.vis('TextDlg', 'tk.cnext', false);
      q.text('TextDlg', 'tk.k.3.1', '英'); q.bg('TextDlg', 'tk.k.3.1', '#E3E9F1');
    }
  },
};
''',
    },
    'temp': {
        'file': '控温.html',
        'title': '控温',
        'screens': ['Main', 'Ctl_2', 'KeypadDlg'],
        'js': r'''
// 接冷却水不是屏上的操作，是开始之前要提醒的一件事。照用户给的样子（2026-12-02）：
// 一个图标 + 下面一行字，直接浮在压暗的画面上，不要白色的卡片底。
// 先是黄色三角警示牌「冷却水未接好」，过两三秒换成绿色对勾「冷却水已接好」——没接好不行，接好了才往下走
const WATER_CARD = sign2('warn', '冷却水未接好', '先接好冷水机的水管，打开冷水机', '冷却水已接好', '可以开始控温了');
const T = {
  title: '控温',
  cards: { water: WATER_CARD },
  init: { screen: 'Main', card: 'water', cardOk: false, kp: null, target: '25.0', run: false, water: false, tr: 25.3 },
  steps: [
    { name: '先接好冷却水', say: '控温之前先接好冷却水。没有冷却水就制冷，热量排不出去，设备会报警并停止控温。', at: ['#card', '', 'top'],
      run: async p => { await p.wait(3400); p.set({ cardOk: true }); await p.wait(2600); p.set({ card: null }); await p.wait(500); },
      end: s => { s.card = null; } },
    { name: '进入通道页', say: '在总览页点顶栏的「通道 2」，进入这个工位的设备控制页。', at: ['Main', '@nav:ch2', 'bottom'],
      run: async p => { await p.tap('Main', '@nav:ch2'); p.set({ screen: 'Ctl_2' }); await p.wait(600); },
      end: s => { s.screen = 'Ctl_2'; } },
    { name: '选控温方式', say: '选控温方式。最常用的是「釜内温度 Tr」：直接控釜里物料的温度。', at: ['Ctl_2', '@mode:0', 'top'],
      run: async p => { await p.tap('Ctl_2', '@mode:0'); await p.wait(1300); } },
    { name: '点目标温度', say: '点「目标 Tr」这一格，弹出数字键盘。', at: ['Ctl_2', 'ctl.target.box', 'bottom'],
      run: async p => { await p.tap('Ctl_2', 'ctl.target.box'); p.set({ kp: { text: '25.0' } }); await p.wait(500); },
      end: s => { s.kp = { text: '25.0' }; } },
    { name: '输入目标温度', say: '输入要到的温度，这里是 10 ℃，点「应用」。', at: ['KeypadDlg', 'kp.title', 'top'], doc: { set: { kp: { text: '10' } }, spot: ['KeypadDlg', '@kp:ok'] },
      run: async p => { await p.wait(500); await p.keys('10'); await p.wait(500); await p.tap('KeypadDlg', '@kp:ok'); p.set({ target: '10.0', kp: null }); await p.wait(500); },
      end: s => { s.target = '10.0'; s.kp = null; } },
    { name: '开始控温', say: '点右边的圆键开始控温。圆键变绿、写着「控温中」；再点一次就是停止。', at: ['Ctl_2', '@temp.toggle', 'left'],
      run: async p => { await p.tap('Ctl_2', '@temp.toggle'); p.set({ run: true }); await p.wait(1500); },
      end: s => { s.run = true; } },
    { name: '冷却水自动打开', say: '需要制冷时设备自己打开冷却水阀，顶栏变成「冷却水已开」，不用手动开。', at: ['Ctl_2', 'top.water', 'bottom'], doc: { set: { water: true } },
      run: async p => { await p.wait(300); p.set({ water: true }); await p.zoom('Ctl_2', 'top.water', 2600); },
      end: s => { s.water = true; } },
    { name: '温度到位', say: '釜内温度向目标靠拢，到了以后一直保持在目标上。', at: ['Ctl_2', 'ctl.tr.box', 'right'], doc: { set: { tr: 10.0 } },
      run: async p => { p.spot('Ctl_2', 'ctl.tr.box'); await p.count('tr', 10.0, 4200); await p.wait(2200); },
      end: s => { s.tr = 10.0; } },
  ],
  render(s, q) {
    q.show('Main', s.screen === 'Main'); q.show('Ctl_2', s.screen === 'Ctl_2'); q.show('KeypadDlg', !!s.kp); q.card(s.card, s.cardOk ? 'ok' : 'bad');
    const tr = s.tr.toFixed(1), tj = s.run ? Math.max(3.5, s.tr - 6.5) : 25.1;
    for (const n of ['Main', 'Ctl_2']) {
      q.text(n, 'top.clock', '14:22'); q.text(n, 'top.date', '2026.12.02');
      q.text(n, 'top.ch2.temp', tr);
      q.swap(n, 'top.ch2.state', s.run ? '待机' : '控温中', s.run ? '控温中' : '待机'); q.bg(n, 'top.ch2.dot', s.run ? '#5BE3A2' : '#A9B4C0');
      q.swap(n, 'top.water', s.water ? '冷却水已关' : '冷却水已开', s.water ? '冷却水已开' : '冷却水已关'); q.bg(n, 'top.water.dot', s.water ? '#5BF08A' : '#9AAABB');
    }
    q.text('Main', 'main.2.tr', tr);
    // 设备控制页：设计稿里画的是「序列跑到第 3 步」的样子，这里改成通道 2 手动控温的样子
    q.text('Ctl_2', 'head.ch', '通道 2'); q.text('Ctl_2', 'head.name', s.run ? '手动控温' : '未运行');
    q.text('Ctl_2', 'head.mode', s.run ? '手动控制 · 制冷中 · 釜内控温 Tr · 热源 TEC' : '手动控制 · 待机 · 未控温');
    for (let i = 0; i < 6; i++) q.vis('Ctl_2', 'seg.' + i, false);
    q.text('Ctl_2', 'head.step', '无序列'); q.text('Ctl_2', 'head.remain', '—'); q.vis('Ctl_2', 'head.end', false);
    q.text('Ctl_2', 'ctl.tr', tr); q.text('Ctl_2', 'ctl.ph', '6.98'); q.text('Ctl_2', 'ctl.sp', s.target); q.text('Ctl_2', 'ctl.target', s.target);
    q.text('Ctl_2', 'ctl.run.t1', s.run ? '控温中' : '未控温', s.run ? '#0A8A4F' : '#4F5B67'); q.text('Ctl_2', 'ctl.run.t2', s.run ? '点按停止' : '点按开始');
    q.css('Ctl_2', 'ctl.run.circle', s.run ? { background: '#00B368', boxShadow: 'inset 0 0 0 2.5px #00B368, 0 0 0 5px rgba(0,179,104,.18)' }
                                           : { background: '#B4BFCC', boxShadow: 'inset 0 0 0 2.5px #B4BFCC, 0 0 0 5px rgba(135,146,160,.16)' });
    q.text('Ctl_2', 'ctl.temp.status', '尽快：不限速，按最大能力到达　·　Tj ' + tj.toFixed(1) + ' ℃　·　Tr − Tj ' + (s.tr - tj >= 0 ? '+' : '−') + Math.abs(s.tr - tj).toFixed(1) + ' K' + (s.water ? '　·　Tc 20.4 ℃ · 冷媒正常' : ''));
    q.text('Ctl_2', 'ctl.stir.val', '关'); q.text('Ctl_2', 'ctl.stir.status', '实测 0 rpm　·　电流 0.00 A'); q.bg('Ctl_2', 'ctl.stir.led', '#C3CCD6');
    if (s.kp) {
      const v = parseFloat(s.kp.text) || 0, pct = x => Math.max(0, Math.min(100, (x + 40) / 220 * 100));
      q.text('KeypadDlg', 'kp.title', '通道 2 · 目标 Tr'); q.text('KeypadDlg', 'kp.value', s.kp.text);
      q.text('KeypadDlg', 'kp.curtext', '当前 ' + tr); q.text('KeypadDlg', 'kp.last', '25.0 ℃'); q.text('KeypadDlg', 'kp.now', tr + ' ℃');
      q.css('KeypadDlg', 'kp.fill', { width: pct(v) + '%' }); q.css('KeypadDlg', 'kp.knob', { left: 'calc(' + pct(v) + '% - 19px)' }); q.css('KeypadDlg', 'kp.cur', { left: pct(s.tr) + '%' });
    }
  },
};
''',
    },
}

TUTORIALS['stir'] = {
    'file': '搅拌与照明.html', 'title': '搅拌与照明', 'screens': ['Ctl_2', 'KeypadDlg'],
    'js': r'''
const T = {
  title: '搅拌与照明',
  init: { kp: null, set: '300', on: false, rpm: 0, lamp: false },
  steps: [
    { name: '找到搅拌', say: '搅拌和照明在「设备控制」页的下半部分，和控温各管各的，互不影响。', at: ['Ctl_2', 'ctl.stir_set.box', 'top'],
      run: async p => { await p.point('Ctl_2', 'ctl.stir_set.box', 900); await p.wait(1500); } },
    { name: '点「转速」', say: '点「转速」这一格，弹出数字键盘。', at: ['Ctl_2', 'ctl.stir_set.box', 'top'],
      run: async p => { await p.tap('Ctl_2', 'ctl.stir_set.box'); p.set({ kp: { text: '300' } }); await p.wait(500); },
      end: s => { s.kp = { text: '300' }; } },
    { name: '输入转速', say: '输入要的转速，这里是 450 rpm，点「应用」。', at: ['KeypadDlg', 'kp.title', 'top'], doc: { set: { kp: { text: '450' } }, spot: ['KeypadDlg', '@kp:ok'] },
      run: async p => { await p.wait(500); await p.keys('450'); await p.wait(500); await p.tap('KeypadDlg', '@kp:ok'); p.set({ set: '450', kp: null }); await p.wait(500); },
      end: s => { s.set = '450'; s.kp = null; } },
    { name: '开始搅拌', say: '点「搅拌」圆键开始。右上角的小灯变绿，下面一行是实测转速和电流。', at: ['Ctl_2', '@stir.toggle', 'top'],
      run: async p => { await p.tap('Ctl_2', '@stir.toggle'); p.set({ on: true }); p.spot('Ctl_2', 'ctl.stir.status'); await p.count('rpm', 450, 2400); await p.wait(1400); },
      end: s => { s.on = true; s.rpm = 450; } },
    { name: '开照明', say: '点「照明」圆键开灯，看釜里的情况；再点一次关灯。', at: ['Ctl_2', '@lamp.toggle', 'top'],
      run: async p => { await p.tap('Ctl_2', '@lamp.toggle'); p.set({ lamp: true }); await p.wait(2000); },
      end: s => { s.lamp = true; } },
    { name: '停止搅拌', say: '要停就再点一次「搅拌」圆键。搅拌停了，控温不受影响。', at: ['Ctl_2', '@stir.toggle', 'top'],
      run: async p => { await p.tap('Ctl_2', '@stir.toggle'); p.set({ on: false }); await p.count('rpm', 0, 1600); await p.wait(2000); },
      end: s => { s.on = false; s.rpm = 0; } },
  ],
  render(s, q) {
    q.show('Ctl_2', true); q.show('KeypadDlg', !!s.kp);
    idleHead(q, 'Ctl_2');
    q.text('Ctl_2', 'top.ch2.temp', '25.3'); q.text('Ctl_2', 'ctl.tr', '25.3'); q.text('Ctl_2', 'ctl.ph', '6.98'); q.text('Ctl_2', 'ctl.sp', '25.0'); q.text('Ctl_2', 'ctl.target', '25.0');
    q.text('Ctl_2', 'ctl.run.t1', '未控温', '#4F5B67'); q.text('Ctl_2', 'ctl.run.t2', '点按开始');
    q.css('Ctl_2', 'ctl.run.circle', { background: '#B4BFCC', boxShadow: 'inset 0 0 0 2.5px #B4BFCC, 0 0 0 5px rgba(135,146,160,.16)' });
    q.text('Ctl_2', 'ctl.temp.status', '尽快：不限速，按最大能力到达　·　Tj 25.1 ℃　·　Tr − Tj +0.2 K');
    q.text('Ctl_2', 'ctl.stir_set', s.set);
    q.text('Ctl_2', 'ctl.stir.val', s.on ? s.set + ' rpm' : '关'); q.bg('Ctl_2', 'ctl.stir.led', s.on ? '#2FD27A' : '#C3CCD6');
    q.text('Ctl_2', 'ctl.stir.status', '实测 ' + Math.round(s.rpm) + ' rpm　·　电流 ' + (s.rpm * 0.82 / 450).toFixed(2) + ' A');
    q.text('Ctl_2', 'ctl.lamp.val', s.lamp ? '开' : '关'); q.bg('Ctl_2', 'ctl.lamp.led', s.lamp ? '#2FD27A' : '#C3CCD6');
    if (s.kp) keypad(q, { text: s.kp.text, title: '通道 2 · 搅拌转速', unit: 'rpm', min: 50, max: 1000, cur: String(Math.round(s.rpm)), last: s.set });
  },
};
''',
}

TUTORIALS['seq'] = {
    'file': '任务序列.html', 'title': '任务序列', 'screens': ['Ctl_2', 'Seq_2', 'StepDlg'],
    'js': r'''
const T = {
  title: '任务序列',
  // n = 序列里现在有几步；phase：edit 编着 / run 跑着；now = 跑到第几步（从 0 数）；pct = 这一步走了百分之几
  init: { screen: 'Ctl_2', dlg: false, n: 5, phase: 'edit', now: 0, pct: 0 },
  steps: [
    { name: '进入任务序列', say: '任务序列 = 把控温、等待、加料这些步骤排好，让设备一步一步自己做。点「任务序列」页签。', at: ['Ctl_2', '@tab:2', 'bottom'],
      run: async p => { await p.tap('Ctl_2', '@tab:2'); p.set({ screen: 'Seq_2' }); await p.wait(700); },
      end: s => { s.screen = 'Seq_2'; } },
    { name: '看懂每一步', say: '一个圆圈是一步，从左到右依次做。圆圈下面三行：做什么、做到多少、怎么做。这一步是用 12 分钟升到 65 ℃。', at: ['Seq_2', 'sq.0', 'bottom'],
      run: async p => { await p.point('Seq_2', 'sq.0', 900); await p.wait(2800); } },
    { name: '加一步', say: '点「＋」在最后加一步，先选这一步做什么。', at: ['Seq_2', 'sq.add', 'bottom'],
      run: async p => { await p.tap('Seq_2', 'sq.add'); p.set({ dlg: true }); await p.wait(600); },
      end: s => { s.dlg = true; } },
    { name: '选步骤类型', say: '控温有四种，另外还有搅拌转速、等待、加料、暂停确认。这里选「等待」。', at: ['StepDlg', 'st.title', 'top'], doc: { spot: ['StepDlg', '@st:pick:5'] },
      run: async p => { await p.wait(1400); await p.tap('StepDlg', '@st:pick:5'); p.set({ dlg: false, n: 6 }); await p.wait(900); },
      end: s => { s.dlg = false; s.n = 6; } },
    { name: '开始序列', say: '步骤排好了，点「开始序列」。最多排 6 步，序列存在设备本机。', at: ['Seq_2', 'seq.start', 'top'],
      run: async p => { await p.tap('Seq_2', 'seq.start'); p.set({ phase: 'run' }); await p.wait(600); },
      end: s => { s.phase = 'run'; } },
    { name: '看进度', say: '正在做的那一步圆圈上显示走了百分之几，上面那一条写着第几步、这一步还剩多久。', at: ['Seq_2', 'sq.0', 'bottom'], doc: { set: { pct: 45 } },
      run: async p => { p.spot('Seq_2', 'sq.0'); await p.count('pct', 45, 3600); await p.wait(1600); },
      end: s => { s.pct = 45; } },
    { name: '暂停和结束', say: '临时停一下点「暂停」，暂停中可以改还没做的步骤；整个不做了点「结束序列」。', at: ['Seq_2', 'seq.pause', 'top'], doc: { also: [['Seq_2', 'seq.stop']] },
      run: async p => { await p.point('Seq_2', 'seq.pause', 1500); await p.point('Seq_2', 'seq.stop', 1500); await p.wait(1200); } },
  ],
  render(s, q) {
    q.show('Ctl_2', s.screen === 'Ctl_2'); q.show('Seq_2', s.screen === 'Seq_2'); q.show('StepDlg', s.dlg);
    const run = s.phase === 'run';
    idleHead(q, 'Ctl_2');
    q.text('Ctl_2', 'top.ch2.temp', '25.3'); q.text('Ctl_2', 'ctl.tr', '25.3'); q.text('Ctl_2', 'ctl.ph', '6.98'); q.text('Ctl_2', 'ctl.sp', '25.0'); q.text('Ctl_2', 'ctl.target', '25.0');
    q.text('Ctl_2', 'ctl.run.t1', '未控温', '#4F5B67'); q.text('Ctl_2', 'ctl.run.t2', '点按开始');
    q.css('Ctl_2', 'ctl.run.circle', { background: '#B4BFCC', boxShadow: 'inset 0 0 0 2.5px #B4BFCC, 0 0 0 5px rgba(135,146,160,.16)' });
    q.text('Ctl_2', 'ctl.temp.status', '尽快：不限速，按最大能力到达　·　Tj 25.1 ℃　·　Tr − Tj +0.2 K');
    q.text('Ctl_2', 'ctl.stir.val', '关'); q.text('Ctl_2', 'ctl.stir.status', '实测 0 rpm　·　电流 0.00 A'); q.bg('Ctl_2', 'ctl.stir.led', '#C3CCD6');
    // 序列页
    idleHead(q, 'Seq_2', run ? '结晶工艺-0824' : '未运行', run ? '程序控制 · 加热中 · 釜内控温 Tr · 热源 加热棒' : '手动控制 · 待机 · 未控温');
    q.text('Seq_2', 'top.ch2.temp', (25.3 + s.pct * 0.4).toFixed(1));
    if (run) {
      for (let i = 0; i < 6; i++) { q.vis('Seq_2', 'seg.' + i, true); q.css('Seq_2', 'seg.' + i + '.fill', { width: i === 0 ? s.pct + '%' : '0%' }); q.css('Seq_2', 'seg.' + i + '.t', { color: i === 0 ? '#00559C' : '#8792A0', fontWeight: i === 0 ? 600 : 400 }); }
      q.text('Seq_2', 'seg.5.t', '6 Wait');
      q.text('Seq_2', 'head.step', '步骤 1 / 6');
      const left = Math.round(720 * (1 - s.pct / 100)); q.text('Seq_2', 'head.remain', '00:' + String(Math.floor(left / 60)).padStart(2, '0') + ':' + String(left % 60).padStart(2, '0'));
      q.vis('Seq_2', 'head.end', true);
    }
    q.vis('Seq_2', 'seq.edit.tip', false);
    q.text('Seq_2', 'seq.sum', s.n + ' / 6 步　·　预计 ' + (s.n === 6 ? '4 h 30 min' : '3 h 30 min'));
    for (let i = 0; i < 6; i++) {
      const k = 'sq.' + i, have = i < s.n, now = run && i === s.now;
      q.vis('Seq_2', k, have); q.vis('Seq_2', k + '.chg', false); q.vis('Seq_2', k + '.lock', false); q.vis('Seq_2', k + '.done', false);
      q.vis('Seq_2', k + '.now', have && now); q.vis('Seq_2', k + '.todo', have && !now);
      q.text('Seq_2', k + '.pct', Math.round(s.pct) + '%');
      q.css('Seq_2', k + '.now', { boxShadow: 'inset 0 0 0 5px #00559C' });
      for (const t of ['.k', '.a', '.d']) q.css('Seq_2', k + t, { color: now ? '#00559C' : t === '.k' ? '#1F2A35' : '#4F5B67' });
      if (i < 5) { q.vis('Seq_2', 'sq.line.' + i, i < s.n - (s.n < 6 ? 0 : 1)); q.bg('Seq_2', 'sq.line.' + i, '#C9D6E5'); }      // 还没做到的连线都是浅色
    }
    q.vis('Seq_2', 'sq.add', s.n < 6 && !run);
    q.text('Seq_2', 'seq.chip', run ? '已开始的序列不可增改' : '点圆圈选中一步，下面改它的参数');
    for (const [id, on] of [['seq.clear', !run], ['seq.discard', false], ['seq.apply', false], ['seq.pause', run], ['seq.confirm', false], ['seq.start', !run], ['seq.stop', run]]) q.vis('Seq_2', id, on);
    q.text('StepDlg', 'st.title', '第 6 步做什么？');
  },
};
''',
}

TUTORIALS['trend'] = {
    'file': '趋势曲线.html', 'title': '趋势曲线', 'screens': ['Ctl', 'ChTrend'],
    'js': r'''
// 设计稿里那块图是空的（曲线是程序现画的），教程里自己画几条像样的：升温 → 保温 → 降温
const CURVES = [
  { color: '#E5484D', f: t => t < .3 ? 25 + 40 * (t / .3) : t < .62 ? 65 : 65 - 45 * Math.min(1, (t - .62) / .3) },                 // Tr
  { color: '#14B8A6', f: t => t < .3 ? 27 + 43 * (t / .3) : t < .62 ? 67 : 62 - 46 * Math.min(1, (t - .62) / .3) },                 // Tj
  { color: '#F59E0B', f: t => t < .3 ? 30 + 41 * (t / .3) : t < .62 ? 67.5 : 60 - 45 * Math.min(1, (t - .62) / .3) },               // Tj 设定
  { color: '#94A3B8', f: t => t < .3 ? 20 : t < .62 ? 22 : 30 },                                                                    // 温差（示意）
  { color: '#64748B', f: t => 34 + 3 * Math.sin(t * 9) },                                                                           // pH（示意）
  { color: '#475569', f: t => t < .05 ? 12 : 44 },                                                                                  // 转速（示意）
];
function chart(s) {
  const W = 1248, H = 354, top = 14, bot = 330;
  // 纵轴「全部」= 0…80 都放进来；「设定值附近」= 只看 55…75 这一段，曲线被拉开了
  const lo = s.near ? 55 : 10, hi = s.near ? 75 : 80, y = v => bot - (v - lo) / (hi - lo) * (bot - top), x = t => 56 + t * (W - 80);
  let g = '';
  for (let k = 0; k <= 4; k++) { const v = lo + (hi - lo) * k / 4, yy = y(v); g += '<line x1="56" x2="' + (W - 24) + '" y1="' + yy + '" y2="' + yy + '" stroke="#E4EAF1"/><text x="46" y="' + (yy + 4) + '" text-anchor="end" font-size="12" fill="#8792A0">' + v.toFixed(0) + '</text>'; }
  for (let i = 0; i < CURVES.length; i++) {
    if (!s.on[i]) continue;
    let d = '';
    for (let k = 0; k <= 120; k++) { const t = k / 120 * s.t; d += (k ? 'L' : 'M') + x(t).toFixed(1) + ' ' + Math.max(top - 40, Math.min(bot + 40, y(CURVES[i].f(t)))).toFixed(1); }
    g += '<path class="curve" style="' + (s.drawn ? 'animation:none;stroke-dashoffset:0' : '') + '" stroke="' + CURVES[i].color + '" d="' + d + '"/>';
  }
  if (s.mark) { const mx = x(s.t * .93); g += '<g class="flag"' + (s.markOld ? ' style="animation:none"' : '') + '><line x1="' + mx + '" x2="' + mx + '" y1="' + top + '" y2="' + bot + '" stroke="#00559C" stroke-width="2" stroke-dasharray="5 4"/><rect x="' + (mx + 2) + '" y="' + top + '" width="60" height="22" rx="4" fill="#00559C"/><text x="' + (mx + 32) + '" y="' + (top + 16) + '" text-anchor="middle" font-size="13" font-weight="600" fill="#fff">标记 1</text></g>'; }
  return '<svg viewBox="0 0 ' + W + ' ' + H + '" width="' + W + '" height="' + H + '" style="display:block"><defs><clipPath id="cp"><rect x="56" y="' + top + '" width="' + (W - 80) + '" height="' + (bot - top) + '"/></clipPath></defs><g clip-path="url(#cp)">' + g.replace(/<line x1="56"[^>]*>|<text x="46"[^>]*>[^<]*<\/text>/g, '') + '</g>' + (g.match(/<line x1="56"[^>]*>|<text x="46"[^>]*>[^<]*<\/text>/g) || []).join('') + '</svg>';
}
const T = {
  title: '趋势曲线',
  init: { screen: 'Ctl', on: [true, true, true, true, true, true], near: false, mark: false, markOld: false, drawn: false, t: .93, say: '窗口 150 min' },
  steps: [
    { name: '进入趋势曲线', say: '想看温度这一路是怎么走过来的，点「趋势曲线」页签。', at: ['Ctl', '@tab:1', 'bottom'],
      run: async p => { await p.tap('Ctl', '@tab:1'); p.set({ screen: 'ChTrend' }); await p.wait(2200); p.set({ drawn: true }); },
      end: s => { s.screen = 'ChTrend'; s.drawn = true; } },
    { name: '六个量的当前值', say: '上面一排是六个量现在的数：釜内温度、夹套温度、夹套设定、内外温差、pH、转速。颜色和图上的线对应。', at: ['ChTrend', 'tr.s.0', 'bottom'],
      run: async p => { await p.point('ChTrend', 'tr.s.0', 800); await p.point('ChTrend', 'tr.s.1', 800); await p.wait(1600); } },
    { name: '关掉一条线', say: '线太多看不清，就点一下那个量把它关掉；再点一次又出来。', at: ['ChTrend', 'tr.s.3', 'bottom'], doc: { set: { on: [true, true, true, false, false, false] }, also: [['ChTrend', 'tr.s.4'], ['ChTrend', 'tr.s.5']] },
      run: async p => { for (const i of [3, 4, 5]) { await p.tap('ChTrend', '@tr:tog:' + i, i !== 3); const on = state.on.slice(); on[i] = false; p.set({ on }); await p.wait(450); } await p.wait(1200); },
      end: s => { s.on = [true, true, true, false, false, false]; } },
    { name: '放大看细节', say: '纵轴选「设定值附近」，只看目标温度上下那一小段，能看出稳不稳、超没超。', at: ['ChTrend', '@yax:1', 'bottom'], doc: { set: { near: true } },
      run: async p => { await p.tap('ChTrend', '@yax:1'); p.set({ near: true }); await p.wait(2400); },
      end: s => { s.near = true; } },
    { name: '打时间标记', say: '做了什么要记一笔（比如加了料），点「时间标记」。图上竖一道线，导出的记录里也有这一条。', at: ['ChTrend', '@tr:mark', 'bottom'], doc: { set: { mark: true, markOld: true, say: '已加第 1 个时间标记' } },
      run: async p => { await p.tap('ChTrend', '@tr:mark'); p.set({ mark: true, say: '已加第 1 个时间标记' }); await p.wait(2200); p.set({ markOld: true }); },
      end: s => { s.mark = true; s.markOld = true; s.say = '已加第 1 个时间标记'; } },
    { name: '拍快照', say: '「拍快照」把图上这一段数据存在本机；「导出快照」再顺手拷到 U 盘。', at: ['ChTrend', '@tr:snap', 'bottom'], doc: { also: [['ChTrend', '@tr:export']] },
      run: async p => { await p.tap('ChTrend', '@tr:snap'); p.set({ say: '快照已存在本机（导出目录 / 快照）' }); await p.wait(1200); await p.point('ChTrend', '@tr:export', 1400); await p.wait(1200); },
      end: s => { s.say = '快照已存在本机（导出目录 / 快照）'; } },
  ],
  render(s, q) {
    q.show('Ctl', s.screen === 'Ctl'); q.show('ChTrend', s.screen === 'ChTrend');
    for (const n of ['Ctl', 'ChTrend']) { q.text(n, 'top.clock', '14:22'); q.text(n, 'top.date', '2026.12.02'); }
    for (let i = 0; i < 6; i++) q.css('ChTrend', 'tr.s.' + i, { opacity: s.on[i] ? 1 : .35 });
    radio(q, 'ChTrend', 'yax', 2, s.near ? 1 : 0);
    q.text('ChTrend', 'tr.win', s.say);
    const key = JSON.stringify([s.on, s.near, s.mark, s.markOld, s.drawn]), box = el('ChTrend', 'tr.chart');
    if (box.dataset.key !== key) { box.dataset.key = key; box.innerHTML = chart(s); }
  },
};
''',
}

TUTORIALS['safety'] = {
    'file': '安全与报警.html', 'title': '安全与报警', 'screens': ['Ctl_2', 'Safety_2', 'KeypadDlg', 'AlarmDlg'],
    'js': r'''
const T = {
  title: '安全与报警',
  init: { screen: 'Ctl_2', kp: null, max: '180.0', alarm: false },
  steps: [
    { name: '进入安全页', say: '设备有一层独立的安全保护：温度超了限值，自动停止控温并报警。限值在「反应釜与安全」页。', at: ['Ctl_2', '@tab:3', 'bottom'],
      run: async p => { await p.tap('Ctl_2', '@tab:3'); p.set({ screen: 'Safety_2' }); await p.wait(700); },
      end: s => { s.screen = 'Safety_2'; } },
    { name: '看懂限值', say: '带「可改」的三行可以自己收紧：釜内温度下限、上限、变温速率。下面两行是设备底线，改不了。', at: ['Safety_2', 'sf.v.1', 'right'], doc: { also: [['Safety_2', 'sf.v.0'], ['Safety_2', 'sf.v.2']] },
      run: async p => { await p.point('Safety_2', 'sf.v.0', 700); await p.point('Safety_2', 'sf.v.1', 700); await p.point('Safety_2', 'sf.v.2', 700); await p.wait(1500); } },
    { name: '改温度上限', say: '这次实验最高只到 100 ℃，把上限收紧到 120 ℃：点「Tr max」这一行。', at: ['Safety_2', '@sf:edit:1', 'bottom'],
      run: async p => { await p.tap('Safety_2', 'sf.v.1'); p.set({ kp: { text: '180.0' } }); await p.wait(500); },
      end: s => { s.kp = { text: '180.0' }; } },
    { name: '输入新的上限', say: '输入 120，点「应用」。限值只能在设备底线之内收紧；序列运行中不能改。', at: ['KeypadDlg', 'kp.title', 'top'], doc: { set: { kp: { text: '120' } }, spot: ['KeypadDlg', '@kp:ok'] },
      run: async p => { await p.wait(500); await p.keys('120'); await p.wait(500); await p.tap('KeypadDlg', '@kp:ok'); p.set({ max: '120.0', kp: null }); await p.wait(900); },
      end: s => { s.max = '120.0'; s.kp = null; } },
    { name: '超限会怎样', say: '温度一旦超过上限，屏上弹出这个：控温已经自动停了，搅拌照常。写着超了多少、现在多少、该怎么办。', at: ['AlarmDlg', 'al.icon', 'left'], doc: { set: { alarm: true }, spot: null },
      run: async p => { await p.wait(400); p.set({ alarm: true }); await p.wait(4200); },
      end: s => { s.alarm = true; } },
    { name: '处理完再确认', say: '先把原因处理掉、等温度回到限值以内，再点「复位（确认）」。确认以后不会自己恢复控温，要重新开始。', at: ['AlarmDlg', 'al.ok', 'right'],
      run: async p => { await p.wait(1800); await p.tap('AlarmDlg', 'al.ok'); p.set({ alarm: false }); await p.wait(800); },
      end: s => { s.alarm = false; } },
    { name: '查报警记录', say: '以前报过什么，点顶栏的铃铛看报警记录；铃铛上的红点是还没确认的条数。', at: ['Safety_2', '@alarms', 'bottom'],
      run: async p => { await p.point('Safety_2', '@alarms', 1200); await p.wait(2600); } },
  ],
  render(s, q) {
    q.show('Ctl_2', s.screen === 'Ctl_2'); q.show('Safety_2', s.screen === 'Safety_2'); q.show('KeypadDlg', !!s.kp); q.show('AlarmDlg', s.alarm);
    for (const n of ['Ctl_2', 'Safety_2']) { idleHead(q, n); q.text(n, 'top.ch2.temp', '25.3'); }
    q.text('Ctl_2', 'ctl.tr', '25.3'); q.text('Ctl_2', 'ctl.ph', '6.98'); q.text('Ctl_2', 'ctl.sp', '25.0'); q.text('Ctl_2', 'ctl.target', '25.0');
    q.text('Ctl_2', 'ctl.run.t1', '未控温', '#4F5B67'); q.text('Ctl_2', 'ctl.run.t2', '点按开始');
    q.css('Ctl_2', 'ctl.run.circle', { background: '#B4BFCC', boxShadow: 'inset 0 0 0 2.5px #B4BFCC, 0 0 0 5px rgba(135,146,160,.16)' });
    q.text('Ctl_2', 'ctl.temp.status', '尽快：不限速，按最大能力到达　·　Tj 25.1 ℃　·　Tr − Tj +0.2 K');
    q.text('Ctl_2', 'ctl.stir.val', '关'); q.text('Ctl_2', 'ctl.stir.status', '实测 0 rpm　·　电流 0.00 A'); q.bg('Ctl_2', 'ctl.stir.led', '#C3CCD6');
    q.text('Safety_2', 'sf.v.1', s.max + ' ℃');
    if (s.kp) keypad(q, { text: s.kp.text, title: '通道 2 · Tr max', unit: '℃', min: -40, max: 180, cur: '25.3', last: '180.0' });
    // 报警弹窗：设计稿里的样例数是 180 ℃ 那一条，换成和这里改的 120 ℃ 对得上的
    q.text('AlarmDlg', 'al.title', 'Tr 超过上限 120.0 ℃（实测 120.4 ℃）'); q.text('AlarmDlg', 'al.when', '通道 2 · 15:06:31');
    q.text('AlarmDlg', 'al.now', '现在实测：Tr 118.6 ℃　Tj 121.0 ℃'); q.text('AlarmDlg', 'al.fix', '怎么办：等釜内温度回到限值以内再确认，再重新开始控温');
    q.vis('AlarmDlg', 'al.all', false); q.css('AlarmDlg', 'al.ok', { left: '535px' });
  },
};
''',
}

TUTORIALS['export'] = {
    'file': '数据导出.html', 'title': '数据导出', 'screens': ['Ctl', 'Export'],
    'js': r'''
const USB_CARD = sign2('warn', 'U 盘还没插', '先把 U 盘插到设备上', 'U 盘已插好', '导出时会一并拷过去');
const DONE_CARD = '<div class="sign">' + signOne('', 'ok', '已导出 2 炉', '已拷到 U 盘') + '</div>';
const T = {
  title: '数据导出',
  cards: { usb: USB_CARD, done: DONE_CARD },
  init: { screen: 'Ctl', pick: [false, false, false, false], int: 1, card: null, cardOk: false, msg: '' },
  steps: [
    { name: '进入数据导出', say: '每一炉的数据都记在设备本机里。要拿走，点「数据导出」页签。', at: ['Ctl', '@tab:4', 'bottom'],
      run: async p => { await p.tap('Ctl', '@tab:4'); p.set({ screen: 'Export' }); await p.wait(700); },
      end: s => { s.screen = 'Export'; } },
    { name: '勾上要的炉次', say: '下面列着本机里的每一炉，最近的在上。点一行就勾上，可以勾好几炉。', at: ['Export', 'ex.r.1', 'top'], doc: { set: { pick: [false, true, true, false] }, also: [['Export', 'ex.r.2']] },
      run: async p => { for (const i of [1, 2]) { await p.tap('Export', '@ex:tog:' + i, i !== 1); const pick = state.pick.slice(); pick[i] = true; p.set({ pick }); await p.wait(500); } await p.wait(1000); },
      end: s => { s.pick = [false, true, true, false]; } },
    { name: '选采样间隔', say: '导出的数据隔多久一个点：间隔越大文件越小。一般用 10 秒；要看细节选 1 秒。', at: ['Export', '@exint:0', 'bottom'], doc: { set: { int: 0 } },
      run: async p => { await p.tap('Export', '@exint:0'); p.set({ int: 0 }); await p.wait(1800); },
      end: s => { s.int = 0; } },
    { name: '插上 U 盘', say: '导出之前把 U 盘插上。没插也能导，只是先存在本机，插上以后再点一次。', at: ['#card', '', 'top'], doc: { set: { card: 'usb', cardOk: false } },
      run: async p => { await p.wait(300); p.set({ card: 'usb', cardOk: false }); await p.wait(2800); p.set({ cardOk: true }); await p.wait(2400); p.set({ card: null }); await p.wait(500); },
      end: s => { s.card = null; } },
    { name: '点「导出所选」', say: '点右下角的「导出所选」。', at: ['Export', 'ex.go', 'top'],
      run: async p => { await p.tap('Export', 'ex.go'); p.set({ card: 'done', cardOk: true, msg: '已导出 2 炉　·　已拷到 U 盘' }); await p.wait(2600); p.set({ card: null }); await p.wait(500); },
      end: s => { s.card = null; s.msg = '已导出 2 炉　·　已拷到 U 盘'; } },
    { name: '导出了什么', say: '每一炉是 3 个 CSV 文件：执行记录、事件日志、采样宽表，用 Excel 就能打开。', at: ['Export', 'ex.chip', 'top'], doc: { set: { msg: '已导出 2 炉　·　已拷到 U 盘' } },
      run: async p => { await p.point('Export', 'ex.chip', 1400); await p.wait(3200); } },
  ],
  render(s, q) {
    q.show('Ctl', s.screen === 'Ctl'); q.show('Export', s.screen === 'Export'); q.card(s.card, s.cardOk ? 'ok' : 'bad');
    for (const n of ['Ctl', 'Export']) { q.text(n, 'top.clock', '14:22'); q.text(n, 'top.date', '2026.12.02'); }
    let cnt = 0;
    for (let i = 0; i < 4; i++) { q.vis('Export', 'ex.r.' + i + '.on', s.pick[i]); q.vis('Export', 'ex.r.' + i + '.off', !s.pick[i]); if (s.pick[i]) cnt++; }
    q.vis('Export', 'ex.all.on', cnt === 4); q.vis('Export', 'ex.all.part', cnt > 0 && cnt < 4); q.vis('Export', 'ex.all.off', cnt === 0);
    q.text('Export', 'ex.count', '已选 ' + cnt + ' / 4'); q.text('Export', 'ex.go.t', '导出所选（' + cnt + '）');
    radio(q, 'Export', 'exint', 3, s.int);
    if (s.msg) q.text('Export', 'ex.chip2', s.msg);
  },
};
''',
}

TUTORIALS['wire'] = {
    'file': '接线.html', 'title': '接线', 'screens': ['P_usb', 'P_apart', 'P_joined'],
    'js': r'''
const DONE_CARD = '<div class="sign">' + signOne('', 'ok', '两根线都接好了', '可以给设备上电、开始使用') + '</div>';
const T = {
  title: '接线',
  cards: { done: DONE_CARD },
  init: { screen: 'P_usb', card: null },
  steps: [
    { name: '平板上的两根线', say: '触摸屏（平板）要接两根线才能用：一根 USB 线，一根电源线。', at: ['P_usb', 'usb.port', 'left'], doc: { also: [['P_usb', 'pw.plug']] },
      run: async p => { p.spot('P_usb', 'usb.port'); await p.wait(1700); p.spot('P_usb', 'pw.plug'); await p.wait(2100); } },
    // 换照片写在「上一步做完以后」里：下一步的标注是贴着新照片上的东西摆的，照片要先换过去
    { name: '接 USB 线', say: 'USB 线：一头插在平板侧面的 USB 口上，另一头接到设备上。插到底，不要松。', at: ['P_usb', 'usb.port', 'left'], doc: { also: [['P_usb', 'usb.cable']] },
      run: async p => { p.spot('P_usb', 'usb.port'); await p.wait(2000); p.spot('P_usb', 'usb.cable'); await p.wait(2600); },
      end: s => { s.screen = 'P_apart'; } },
    { name: '认电源线的两个头', say: '电源线有两个头要对上：平板这边是黑色的圆插头（线上带一个磁环），设备那边是一个金属圆座。', at: ['P_apart', 'pw.plug', 'left'], doc: { also: [['P_apart', 'pw.jack'], ['P_apart', 'pw.bead']] },
      run: async p => { await p.wait(500); p.spot('P_apart', 'pw.plug'); await p.wait(2000); p.spot('P_apart', 'pw.bead'); await p.wait(1500); p.spot('P_apart', 'pw.jack'); await p.wait(2400); },
      end: s => { s.screen = 'P_joined'; } },
    { name: '插上电源', say: '把圆插头对准金属圆座，一直插到底。', at: ['P_joined', 'pw.join', 'right'],
      run: async p => { await p.wait(500); p.spot('P_joined', 'pw.join'); await p.wait(3600); } },
    { name: '接好了', say: 'USB 线和电源线都接好，平板就可以用了。', at: ['#card', '', 'top'], doc: { set: { card: 'done' } },
      run: async p => { p.set({ card: 'done' }); await p.wait(3600); p.set({ card: null }); await p.wait(400); } },
  ],
  render(s, q) {
    for (const n of ['P_usb', 'P_apart', 'P_joined']) q.show(n, s.screen === n);
    q.card(s.card, 'ok');
  },
};
''',
}

PLAYER_CSS = r'''
/* 浅色、偏说明书的样子。蓝 = 界面本身的主色（当前在哪）；红 = 标注（序号、圈出来的地方），和屏上的东西分得开 */
:root{--bg:#F3F5F8;--panel:#FFFFFF;--line:#DDE3EB;--ink:#1B2633;--dim:#6B7887;--soft:#EEF3F9;--brand:#00559C;--mark:#E00010}
*{box-sizing:border-box}
html,body{margin:0;min-height:100%;background:var(--bg);color:var(--ink);
  font-family:'SF Pro Display','SF Pro Text',-apple-system,BlinkMacSystemFont,'PingFang SC','Helvetica Neue','Microsoft YaHei UI',sans-serif;-webkit-font-smoothing:antialiased}
button{font-family:inherit;cursor:pointer}
#app{display:grid;grid-template-columns:var(--side) var(--w);gap:20px;justify-content:center;align-items:start;padding:20px 16px}
/* 左边：功能点 */
#side{background:var(--panel);border:1px solid var(--line);border-radius:12px;padding:18px 14px;display:flex;flex-direction:column;gap:14px}
#side h1{margin:0 6px;font-size:13px;font-weight:600;letter-spacing:2px;color:var(--dim)}
#topics{display:flex;flex-direction:column;gap:2px}
.topic{display:flex;align-items:center;justify-content:space-between;height:40px;padding:0 12px;border-radius:8px;font-size:15px;color:var(--dim)}
.topic.on{background:var(--soft);color:var(--brand);font-weight:600}
.topic{text-decoration:none}a.topic:hover{background:#F6F8FB;color:var(--ink)}
.topic small{font-size:11px;color:#A3AEBB;border:1px solid var(--line);border-radius:10px;padding:1px 7px}
#steps{display:flex;flex-direction:column;margin:2px 0 6px 12px;padding-left:6px}
.step{position:relative;display:flex;align-items:center;gap:10px;height:38px;padding:0 8px;border:0;border-radius:8px;background:transparent;text-align:left;font-size:14px;color:var(--ink)}
.step:hover{background:#F6F8FB}
.step:not(:last-child)::after{content:'';position:absolute;left:19px;top:30px;width:2px;height:16px;background:var(--line)}
.step.done:not(:last-child)::after{background:var(--brand)}
.num{flex:none;width:24px;height:24px;border-radius:50%;border:1.5px solid #B9C4D1;color:var(--dim);font-size:13px;font-weight:600;display:flex;align-items:center;justify-content:center;background:#fff;font-variant-numeric:tabular-nums}
.step.done .num{border-color:var(--brand);color:var(--brand)}
.step.now{font-weight:600}
.step.now .num{border-color:var(--mark);background:var(--mark);color:#fff}
/* 右边：标题 + 画面 */
#main{display:flex;flex-direction:column;gap:12px;min-width:0}
#head{display:flex;align-items:center;gap:10px;height:32px}
#head .tag{font-size:12px;font-weight:600;letter-spacing:1px;color:var(--brand);background:#E3EEF9;border-radius:6px;padding:4px 9px}
#head b{font-size:20px;font-weight:700}
#head .of{margin-left:auto;font-size:13px;color:var(--dim);font-variant-numeric:tabular-nums}
#frame{width:var(--w);height:calc(var(--w)*.5625);position:relative;border-radius:10px;overflow:hidden;background:#fff;
  box-shadow:0 0 0 1px var(--line),0 12px 32px rgba(27,38,51,.12)}
#stage{position:absolute;left:0;top:0;width:1280px;height:720px;transform-origin:0 0;transform:scale(var(--k))}
#stage>.scr{position:absolute;left:0;top:0;width:1280px;height:720px;transition:opacity .28s}
#stage>.scr.off{opacity:0;visibility:hidden;pointer-events:none}
#stage button{cursor:default}
/* 切换的样子：页面是淡入 + 略微放大着进来；弹窗是从下面一点弹上来 */
#stage>.scr{transition:opacity .3s,transform .3s}
#stage>.scr.off{transform:scale(1.012)}
#stage>.scr.dlg section{transition:transform .3s cubic-bezier(.2,.9,.3,1.2)}
#stage>.scr.dlg.off{transform:none}
#stage>.scr.dlg.off section{transform:translateY(26px) scale(.95)}
/* 不在屏上的那种提醒（接冷却水之类）：画面压暗，图标和字直接浮在上面，不垫白卡 */
#card{position:absolute;inset:0;display:flex;align-items:center;justify-content:center;background:rgba(10,20,36,.84);opacity:0;visibility:hidden;transition:opacity .3s,visibility .3s}
#card.on{opacity:1;visibility:visible}
.sign{position:relative;width:560px;height:300px;margin-top:70px}
.sign .one{position:absolute;inset:30px 0 0;display:flex;flex-direction:column;align-items:center;gap:10px;text-align:center;transition:opacity .35s,transform .35s}
.sign svg{overflow:visible;filter:drop-shadow(0 8px 20px rgba(0,0,0,.35))}
.sign b{font-size:30px;font-weight:600;color:#fff;margin-top:10px;letter-spacing:1px}
.sign span{font-size:17px;color:#C5D0DE}
/* 两段：警示牌 → 对勾 */
#card[data-phase="bad"] .ok,#card[data-phase="ok"] .bad{opacity:0;transform:scale(.7)}
#card.on[data-phase="bad"] .bad svg{animation:warn-in .5s cubic-bezier(.2,.9,.3,1.5) both,warn-shake .5s .5s ease-in-out}
.sign .halo{transform-origin:80px 92px;animation:halo 1.3s ease-out infinite}
.sign .bang{animation:bang 1.3s ease-in-out infinite}
.sign .tick{stroke-dasharray:100;stroke-dashoffset:100}
#card[data-phase="ok"] .ok svg{animation:warn-in .45s cubic-bezier(.2,.9,.3,1.5) both}
#card[data-phase="ok"] .tick{animation:tick .4s .3s ease-out forwards}
@keyframes warn-in{from{transform:scale(.2);opacity:0}}
@keyframes warn-shake{20%{transform:rotate(-7deg)}40%{transform:rotate(6deg)}60%{transform:rotate(-4deg)}80%{transform:rotate(2deg)}}
@keyframes halo{from{transform:scale(1);opacity:.75}to{transform:scale(1.32);opacity:0}}
@keyframes bang{50%{opacity:.35}}
@keyframes tick{to{stroke-dashoffset:0}}
/* 趋势图上的线：一笔一笔画出来 */
.curve{fill:none;stroke-width:2.5;stroke-linejoin:round;stroke-dasharray:3000;stroke-dashoffset:3000;animation:draw 1.8s ease-out forwards;transition:opacity .3s}
@keyframes draw{to{stroke-dashoffset:0}}
.flag{animation:pop-flag .4s cubic-bezier(.2,.9,.3,1.4) both;transform-origin:50% 100%}
@keyframes pop-flag{from{transform:scaleY(0)}}
/* 放大给人看的那个元素（顶栏上的小字） */
.zoomed{transition:transform .35s cubic-bezier(.2,.9,.3,1.2),background .3s,box-shadow .3s;transform:scale(1.6);background:#0A2A55;box-shadow:0 0 0 10px #0A2A55,0 10px 30px rgba(0,0,0,.4);border-radius:6px;position:relative;z-index:5}
.unzoom{transition:transform .3s,background .3s,box-shadow .3s}
/* 圈出「看这里」的那个框 */
#spot{position:absolute;border-radius:14px;box-shadow:0 0 0 3px var(--mark),0 0 0 9px rgba(224,0,16,.16);opacity:0;transition:opacity .2s;pointer-events:none}
#spot.on{opacity:1;animation:spot 1.2s ease-in-out infinite}
@keyframes spot{50%{box-shadow:0 0 0 3px var(--mark),0 0 0 15px rgba(224,0,16,.06)}}
/* 画面上的标注：带圈的序号 + 一句话，贴在要点的那个地方旁边 */
#note{position:absolute;left:0;top:0;max-width:340px;display:flex;gap:12px;align-items:flex-start;padding:14px 16px 14px 14px;border-radius:14px;background:#fff;
  box-shadow:0 0 0 1px rgba(27,38,51,.10),0 10px 28px rgba(27,38,51,.22);opacity:0;transition:opacity .25s;pointer-events:none}
#note.on{opacity:1}
#note.on .n{animation:pop .4s cubic-bezier(.2,.9,.3,1.4)}
@keyframes pop{from{transform:scale(.3)}}
#note .n{flex:none;width:32px;height:32px;border-radius:50%;background:var(--mark);color:#fff;font-size:17px;font-weight:700;display:flex;align-items:center;justify-content:center}
#note .t{font-size:17px;line-height:1.5;color:#1B2633;padding-top:3px;text-wrap:pretty}
/* 手指 */
#finger{position:absolute;left:0;top:0;width:54px;height:54px;margin:-27px 0 0 -27px;border-radius:50%;
  background:rgba(255,255,255,.42);box-shadow:0 0 0 2px rgba(255,255,255,.95),0 0 0 3.5px rgba(10,42,85,.55),0 6px 16px rgba(0,0,0,.30);
  transition:transform .5s cubic-bezier(.4,0,.2,1),opacity .25s;pointer-events:none;opacity:0}
#finger i{position:absolute;inset:0;border-radius:50%;transition:transform .12s,background .12s}
#finger.down i{transform:scale(.72);background:rgba(10,42,85,.35)}
#ring{position:absolute;width:54px;height:54px;margin:-27px 0 0 -27px;border-radius:50%;border:3px solid #fff;opacity:0;pointer-events:none}
#ring.go{animation:ring .45s ease-out}
@keyframes ring{from{opacity:.9;transform:scale(.6)}to{opacity:0;transform:scale(2.1)}}
/* 录视频时的版面（地址带 #rec，见 record.swift）：画面尽量大，底下留一条放字幕 */
#sub{display:none}
body.rec #app{padding:18px 16px 0}
body.rec #sub{display:flex;align-items:center;justify-content:center;grid-column:1 / -1;height:92px;font-size:30px;font-weight:500;color:var(--ink);text-align:center;line-height:1.35;padding:0 40px;text-wrap:balance}
/* 出手册图（manual.py 用）：页面上只留画面本身，摆在左上角正好 1280×720；说明文字手册里另排，这儿不要标注和手指 */
body.doc #side,body.doc #head,body.doc #sub,body.doc #note,body.doc #finger,body.doc #ring{display:none}
body.doc #app{display:block;padding:0}
body.doc #frame{border-radius:0;box-shadow:none}
body.doc *{transition:none!important;animation:none!important}
body.doc .tick{stroke-dashoffset:0}
body.doc #spot{opacity:1;box-shadow:0 0 0 4px var(--mark),0 0 0 10px rgba(224,0,16,.16)}
#badge{position:absolute;width:40px;height:40px;margin:-20px 0 0 -20px;border-radius:50%;background:var(--mark);color:#fff;font-size:22px;font-weight:700;display:none;align-items:center;justify-content:center;box-shadow:0 0 0 3px #fff,0 4px 10px rgba(0,0,0,.3)}
body.doc #badge.on{display:flex}
.also{position:absolute;border-radius:14px;box-shadow:0 0 0 4px var(--mark),0 0 0 10px rgba(224,0,16,.16);pointer-events:none}
/* 窄屏：功能点挪到画面下面 */
@media (max-width:860px){#app{grid-template-columns:var(--w)}#side{order:2}}
@media (prefers-reduced-motion:reduce){#finger{transition:opacity .2s}#spot.on,.sign svg,.sign .halo,.sign .bang{animation:none!important}.sign .tick{stroke-dashoffset:0}}
'''

PLAYER_JS = r'''
// ── 播放器：所有教程共用 ──
const $ = (s, r) => (r || document).querySelector(s);
const scr = n => $('#scr-' + n);
// 找元素：平常按名字（data-id）；'@xxx' = 按「点了做什么」找（data-act，设计稿里按键只有这个）；n 以 # 开头 = 直接是页面上的某一块
const el = (n, id) => n[0] === '#' ? $(n + '>div') || $(n) : scr(n).querySelector(id[0] === '@' ? '[data-act="' + id.slice(1) + '"]' : '[data-id="' + id + '"]');
const stage = $('#stage'), finger = $('#finger'), ring = $('#ring'), spot = $('#spot');
let state = {}, at = 0, playing = false, run = 0, zoomed = null;
// ── 录成视频（ui/tutorial/record.swift 来开这个页面）──
// 地址带 #rec：不自己开始播，等录制程序叫 recStart(每一步旁白有多长)。每一步至少演到旁白念完；
// 每一步开始的时刻记在 __marks 里（录制程序照着它把旁白一段段对上去）；全演完置 __done，不再循环
const REC_MODE = location.hash === '#rec';
let REC = null;
window.__marks = []; window.__done = false; window.__t0 = 0;
// ── 出手册图（ui/tutorial/manual.py）──
// docShot(i)：停在第 i 步（从 0 数）开始之前的样子，把这一步要点的地方圈出来，框的右上角挂上序号。
// 步骤里可以写 doc: { set: {…}, spot: ['页面', '元素'] 或 null, also: [[页面, 元素]…] }——set 是这张图另外要改的状态
//（比如键盘上已经打好了字），spot 是圈哪里（不写就圈标注贴着的那个元素，null = 这张不圈），also 是另外还要圈的几处
window.docShot = i => {
  document.body.classList.add('doc');
  document.documentElement.style.setProperty('--w', '1280px'); document.documentElement.style.setProperty('--k', 1);
  run++; at = i; state = stateBefore(i);
  const st = T.steps[i], d = st.doc || {};
  if (d.set) Object.assign(state, d.set);
  render();
  const sp = d.spot === undefined ? (st.at[0][0] === '#' ? null : st.at) : d.spot, badge = $('#badge');
  spot.classList.remove('on'); badge.classList.remove('on');
  document.querySelectorAll('.also').forEach(e => e.remove());
  // 序号挂在红框的右上角：左上角常常是这一格的名字（「账号」「密码」），不能盖。
  // 要圈的东西很小（顶栏上的一个名字）时挂在角上会把它整个盖住，改挂到框的正下方
  if (sp) {
    const e = el(sp[0], sp[1]); spotOn(e); const b = box(e), small = b.w < 150 && b.h < 60;
    badge.textContent = i + 1; badge.classList.add('on');
    badge.style.left = (small ? b.x + b.w / 2 : Math.min(1254, b.x + b.w + 6)) + 'px'; badge.style.top = (small ? b.y + b.h + 30 : Math.max(26, b.y - 6)) + 'px';
  }
  // 这一步还提到的别的地方：也圈上，不挂序号
  for (const m of d.also || []) {
    const b = box(el(m[0], m[1])), x = document.createElement('div'); x.className = 'also';
    Object.assign(x.style, { left: (b.x - 6) + 'px', top: (b.y - 6) + 'px', width: (b.w + 12) + 'px', height: (b.h + 12) + 'px' });
    stage.appendChild(x);
  }
  return T.steps.length;
};
window.recStart = durs => { REC = durs; window.__t0 = performance.now(); window.__marks = []; window.__done = false; go(0, true); return T.steps.length; };      // run：每次重新开始播就加一，老的那一趟看到号变了就自己停

function fit() {
  // 画面按窗口大小整体缩放：左边留给功能点那一栏，上面留给标题
  const narrow = innerWidth <= 860, side = narrow ? 0 : 232;
  // 录视频时不封顶在 1280：1920×1080 的画幅里画面能放多大放多大，底下再让出字幕那一条
  const w = REC_MODE ? Math.min(innerWidth - 32 - side - 20, (innerHeight - 180) * 16 / 9)
                     : Math.max(300, Math.min(1280, innerWidth - 32 - (narrow ? 0 : side + 20), (innerHeight - 84) * 16 / 9));
  const r = document.documentElement.style;
  r.setProperty('--side', side + 'px'); r.setProperty('--w', w + 'px'); r.setProperty('--k', w / 1280);
}
const q = {
  show(n, on) { scr(n).classList.toggle('off', !on); },
  text(n, id, t, color) {
    const e = el(n, id); if (!e) return;
    if (color) e.style.color = color;
    // 里面还夹着别的元素（数后面那个小小的 ℃）：只换头一段字，不把单位冲掉
    if (e.children.length) { const f = [...e.childNodes].find(c => c.nodeType === 3 && c.nodeValue.trim()); if (f) { if (f.nodeValue !== t) f.nodeValue = t; return; } }
    if (e.textContent !== t) e.textContent = t;
  },
  vis(n, id, on) { const e = el(n, id); if (e) e.style.visibility = on ? 'visible' : 'hidden'; },
  bg(n, id, c) { const e = el(n, id); if (e) e.style.background = c; },
  css(n, id, o) { const e = el(n, id); if (e) Object.assign(e.style, o); },
  // phase：这张卡现在演到哪一段（先警示、后对勾这种分两段的），样式按它切
  card(name, phase) { const c = $('#card'); if (name && c.dataset.name !== name) { c.firstElementChild.innerHTML = T.cards[name]; c.dataset.name = name; } if (name) c.dataset.phase = phase || ''; c.classList.toggle('on', !!name); },
  // 元素里面夹着图标、圆点时不能整个换字：只把里面那一段字换掉
  swap(n, id, from, to) {
    const e = el(n, id); if (!e) return;
    const w = document.createTreeWalker(e, NodeFilter.SHOW_TEXT);
    for (let t; (t = w.nextNode());) if (t.nodeValue.includes(from)) t.nodeValue = t.nodeValue.replace(from, to);
  },
};
function render() { T.render(state, q); }
// ── 各个教程共用的画面零件 ──
// 下面三个都写成 function：教程脚本排在播放器前面，一开头就要用它们拼牌子，const 那时候还没生效
function signIcons() { return {
  warn: '<path class="halo" d="M80 14 148 132H12Z" fill="none" stroke="#FFC400" stroke-width="10" stroke-linejoin="round"/><path d="M80 14 148 132H12Z" fill="#FFC400" stroke="#1B2633" stroke-width="9" stroke-linejoin="round"/><rect class="bang" x="73" y="52" width="14" height="44" rx="7" fill="#1B2633"/><circle class="bang" cx="80" cy="113" r="8" fill="#1B2633"/>',
  ok: '<circle cx="80" cy="75" r="60" fill="#7AC943"/><path class="tick" d="M50 77 72 99 112 55" fill="none" stroke="#fff" stroke-width="15" stroke-linecap="round" stroke-linejoin="round"/>',
}; }
function signOne(cls, kind, title, sub) { return '<div class="one ' + cls + '"><svg viewBox="0 0 160 150" width="150" height="140">' + signIcons()[kind] + '</svg><b>' + title + '</b><span>' + sub + '</span></div>'; }
// 一张「先是这样 → 后来那样」的牌子：先出第一种图标和字，脚本里把 cardOk 置上以后换成绿对勾
function sign2(kind, t1, s1, t2, s2) { return '<div class="sign">' + signOne('bad', kind, t1, s1) + signOne('ok', 'ok', t2, s2) + '</div>'; }
// 设计稿的通道页画的都是「通道 1 的序列跑到第 3 步」。大多数教程要的是通道 2 手里没活的样子：
// 表头改成待机、进度条和「结束序列」收起来、顶栏的钟对齐。name / mode 给了就按给的写
function idleHead(q, n, name, mode) {
  q.text(n, 'top.clock', '14:22'); q.text(n, 'top.date', '2026.12.02');
  q.text(n, 'head.ch', '通道 2'); q.text(n, 'head.name', name || '未运行'); q.text(n, 'head.mode', mode || '手动控制 · 待机 · 未控温');
  for (let i = 0; i < 6; i++) q.vis(n, 'seg.' + i, false);
  q.text(n, 'head.step', '无序列'); q.text(n, 'head.remain', '—'); q.vis(n, 'head.end', false);
}
// 一组圆点单选按「选了第几个」改样子（设计稿里的名字是 rg.<组>.<第几个>）
function radio(q, n, group, count, sel) {
  for (let i = 0; i < count; i++) {
    const on = i === sel, id = 'rg.' + group + '.' + i;
    q.css(n, id, { color: on ? '#00559C' : '#4F5B67', fontWeight: on ? 600 : 400 });
    q.css(n, id + '.ring', { boxShadow: 'inset 0 0 0 2px ' + (on ? '#00559C' : '#A9B7C6') });
    q.css(n, id + '.in', { background: on ? '#00559C' : 'transparent' });
  }
}
// 数字键盘按现在的状态摆出来。kp = { text, title, unit, min, max, cur, last }
function keypad(q, kp) {
  const pct = x => Math.max(0, Math.min(100, (x - kp.min) / (kp.max - kp.min) * 100)), v = parseFloat(kp.text) || 0;
  q.text('KeypadDlg', 'kp.title', kp.title); q.text('KeypadDlg', 'kp.value', kp.text); q.text('KeypadDlg', 'kp.unit', kp.unit);
  q.text('KeypadDlg', 'kp.min', String(kp.min).replace('-', '−')); q.text('KeypadDlg', 'kp.max', String(kp.max));
  q.text('KeypadDlg', 'kp.curtext', '当前 ' + kp.cur); q.text('KeypadDlg', 'kp.last', kp.last + ' ' + kp.unit); q.text('KeypadDlg', 'kp.now', kp.cur + ' ' + kp.unit);
  q.css('KeypadDlg', 'kp.fill', { width: pct(v) + '%' }); q.css('KeypadDlg', 'kp.knob', { left: 'calc(' + pct(v) + '% - 19px)' }); q.css('KeypadDlg', 'kp.cur', { left: pct(parseFloat(kp.cur) || 0) + '%' });
}
// 某个元素在 1280×720 画面里的位置（和窗口缩放无关）
function box(e) {
  const k = stage.getBoundingClientRect().width / 1280, s = stage.getBoundingClientRect(), r = e.getBoundingClientRect();
  return { x: (r.left - s.left) / k, y: (r.top - s.top) / k, w: r.width / k, h: r.height / k };
}
class Stop extends Error {}
function player(id) {
  const alive = () => { if (id !== run) throw new Stop(); };
  const wait = ms => new Promise((ok, no) => setTimeout(() => { try { alive(); ok(); } catch (e) { no(e); } }, ms));
  const moveTo = async (e, ms) => {
    const b = box(e);
    finger.style.opacity = 1;
    finger.style.transitionDuration = ms + 'ms,250ms';
    finger.style.transform = 'translate(' + (b.x + b.w / 2) + 'px,' + (b.y + b.h / 2 + Math.min(10, b.h / 5)) + 'px)';
    await wait(ms + 40);
    return b;
  };
  const p = {
    wait,
    set(patch) { alive(); Object.assign(state, patch); render(); },
    // 只是指给人看，不点
    async point(n, id, ms) { const e = el(n, id); spotOn(e); await moveTo(e, 600); await wait(ms || 600); spot.classList.remove('on'); },
    // 手指移过去点一下
    async tap(n, id, quick) {
      const e = el(n, id);
      if (!quick) spotOn(e);
      const b = await moveTo(e, quick ? 230 : 620);
      if (!quick) await wait(380);
      finger.classList.add('down');
      ring.style.left = (b.x + b.w / 2) + 'px'; ring.style.top = (b.y + b.h / 2 + Math.min(10, b.h / 5)) + 'px';
      ring.classList.remove('go'); void ring.offsetWidth; ring.classList.add('go');
      const old = e.style.filter; e.style.filter = 'brightness(.88)';
      await wait(quick ? 110 : 170);
      finger.classList.remove('down'); e.style.filter = old; spot.classList.remove('on');
      await wait(quick ? 60 : 160);
    },
    // 只圈出来，手指不过去（看数在变的那种）
    spot(n, id) { finger.style.opacity = 0; spotOn(el(n, id)); },
    // 把一个小东西放大给人看一会儿（顶栏上的状态字）
    async zoom(n, id, ms) {
      const e = el(n, id); finger.style.opacity = 0; spot.classList.remove('on');
      e.classList.remove('unzoom'); e.classList.add('zoomed'); zoomed = e;
      await wait(ms);
      e.classList.add('unzoom'); e.classList.remove('zoomed'); zoomed = null;
      await wait(350);
    },
    // 一个数慢慢变过去（温度往目标走）：先快后慢，像真的在逼近
    async count(key, to, ms) {
      const from = state[key], t0 = performance.now();
      for (;;) {
        const k = Math.min(1, (performance.now() - t0) / ms), ease = 1 - Math.pow(1 - k, 2.4);
        p.set({ [key]: from + (to - from) * ease });
        if (k >= 1) break;
        await new Promise(r => requestAnimationFrame(r)); alive();
      }
    },
    // 数字键盘：一个数一个数地点。第一下是「重新输」，把原来的数顶掉
    async keys(text) {
      let cur = '';
      for (const ch of text) { await p.tap('KeypadDlg', '@kp:key:' + ch, true); cur += ch; p.set({ kp: Object.assign({}, state.kp, { text: cur }) }); await wait(140); }
    },
    // 在弹出的键盘上一个字母一个字母地点
    async type(text) {
      for (const ch of text) {
        const key = [...scr('TextDlg').querySelectorAll('[data-id^="tk.k."]')].find(k => k.textContent.trim() === ch);
        if (key) await p.tap('TextDlg', key.dataset.id, true);
        p.set({ kb: Object.assign({}, state.kb, { text: state.kb.text + ch }) });
      }
    },
  };
  return p;
}
function spotOn(e) {
  const b = box(e), m = 6;
  Object.assign(spot.style, { left: (b.x - m) + 'px', top: (b.y - m) + 'px', width: (b.w + 2 * m) + 'px', height: (b.h + 2 * m) + 'px' });
  spot.classList.add('on');
}
// 第 i 步开始之前画面是什么样：从头把前面每一步的「做完以后」叠一遍
function stateBefore(i) {
  const s = JSON.parse(JSON.stringify(T.init));
  for (let k = 0; k < i; k++) if (T.steps[k].end) T.steps[k].end(s);
  return s;
}
const note = $('#note');
// 标注摆在哪：贴着这一步要点的那个元素，放在它的左 / 上 / 下，出了画面就往回收
function noteOn() {
  const st = T.steps[at], e = el(st.at[0], st.at[1]);
  $('#note .n').textContent = at + 1; $('#note .t').textContent = st.say;
  const b = box(e), w = note.offsetWidth, h = note.offsetHeight, gap = 22, side = st.at[2];
  let x = side === 'left' ? b.x - w - gap : side === 'right' ? b.x + b.w + gap : b.x + b.w / 2 - w / 2;
  let y = side === 'left' || side === 'right' ? b.y + b.h / 2 - h / 2 : side === 'top' ? b.y - h - gap : b.y + b.h + gap;
  if (st.at[0][0] === '#') y -= 24;        // 贴着牌子的：牌子上的图标会蹦、外面还有一圈光，标注再让开一点
  x = Math.max(16, Math.min(1280 - w - 16, x)); y = Math.max(16, Math.min(720 - h - 16, y));
  note.style.transform = 'translate(' + x + 'px,' + y + 'px)';
  note.classList.add('on');
}
function chrome() {
  $('#head .of').textContent = '第 ' + (at + 1) + ' 步，共 ' + T.steps.length + ' 步';
  $('#sub').textContent = T.steps[at].say;
  [...document.querySelectorAll('.step')].forEach((d, i) => { d.className = 'step' + (i < at ? ' done' : i === at ? ' now' : ''); if (i === at) d.setAttribute('aria-current', 'step'); else d.removeAttribute('aria-current'); });
  noteOn();
}
function go(i, autoplay) {
  run++;
  at = Math.max(0, Math.min(T.steps.length - 1, i));
  state = stateBefore(at); render();
  spot.classList.remove('on'); finger.classList.remove('down');
  if (zoomed) { zoomed.classList.remove('zoomed'); zoomed = null; }
  playing = !!autoplay; chrome();
  if (playing) play(run);
}
async function play(id) {
  const p = player(id);
  try {
    for (;;) {
      const began = performance.now();
      if (REC) window.__marks.push(began - window.__t0);
      await p.wait(450);
      // 录视频：先让旁白说上一大半再动手。不然手指一下就点完了，画面早早换成了下一个样子，话还在讲上一件事
      if (REC) await p.wait(Math.max(0, Math.min((REC[at] || 0) * 0.55, (REC[at] || 0) - 1200)));
      await T.steps[at].run(p);
      // 录视频：这一步的动作演完了旁白还没念完，就等它念完（再留半秒的气口）
      if (REC) { const left = (REC[at] || 0) + 900 - (performance.now() - began); if (left > 0) await p.wait(left); }
      // 这一步演完：把画面对到「做完以后」的样子（脚本里中途改的和 end 写的万一不一致，以 end 为准）
      state = stateBefore(at + 1); render();
      if (at === T.steps.length - 1) break;
      note.classList.remove('on');
      await p.wait(450);
      at++; chrome();
    }
    // 演完停一会儿，从头再来：页面上没有播放键，放着就一直循环；想看哪一步点左边
    finger.style.opacity = 0;
    if (REC) { await p.wait(1200); window.__done = true; return; }
    await p.wait(2500);
    note.classList.remove('on');
    await p.wait(400);
    go(0, true);
  } catch (e) { if (!(e instanceof Stop)) throw e; }
}
function init() {
  document.title = T.title + ' · 使用教程';
  $('#head b').textContent = T.title;
  const topics = $('#topics');
  for (const [name, file] of TOPICS) {
    const here = name === T.title;
    const t = document.createElement(file && !here ? 'a' : 'div');
    t.className = 'topic' + (here ? ' on' : '');
    t.textContent = name;
    if (file && !here) t.href = file;
    if (!file) { const m = document.createElement('small'); m.textContent = '待制作'; t.appendChild(m); }
    topics.appendChild(t);
    if (!here) continue;
    // 当前这个功能点下面，把它的每一步列出来：带圈的序号 + 短名字，点一下从那一步开始演
    const list = document.createElement('div'); list.id = 'steps';
    T.steps.forEach((s, i) => {
      const b = document.createElement('button'); b.className = 'step';
      const n = document.createElement('span'); n.className = 'num'; n.textContent = i + 1;
      b.append(n, s.name); b.onclick = () => go(i, true); list.appendChild(b);
    });
    topics.appendChild(list);
  }
  addEventListener('resize', () => { fit(); noteOn(); }); fit();
  // 地址后面带 #3 = 停在第 3 步不播（出图自查用）；不带就从头自动播
  const h = parseInt(location.hash.slice(1), 10);
  if (REC_MODE) { document.body.classList.add('rec'); fit(); go(0, false); }
  else if (h >= 1) go(h - 1, false); else go(0, true);
}
init();
'''

PAGE = '''<!doctype html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>{title} · 使用教程</title>
<style>{css}</style>
</head>
<body>
<div id="app">
  <nav id="side" aria-label="功能点"><h1>使用教程</h1><div id="topics"></div></nav>
  <div id="main">
    <div id="head"><span class="tag">当前演示</span><b></b><span class="of"></span></div>
    <div id="frame"><div id="stage">
{screens}
      <div id="card"><div></div></div>
      <div id="spot"></div><div id="badge"></div><div id="note"><span class="n"></span><span class="t"></span></div><div id="ring"></div><div id="finger"><i></i></div>
    </div></div>
  </div>
  <div id="sub"></div>
</div>
<script>{script}{player}</script>
</body>
</html>
'''


def build(key):
    t = TUTORIALS[key]
    screens = '\n'.join(f'      <div class="scr off{" dlg" if n.endswith("Dlg") else ""}" id="scr-{n}">{screen(n)}</div>' for n in t['screens'])
    import json
    topics = 'const TOPICS = ' + json.dumps(TOPICS, ensure_ascii=False) + ';'
    html = PAGE.format(title=t['title'], css=PLAYER_CSS, screens=screens, script=topics + t['js'], player=PLAYER_JS)
    out = HERE / t['file']
    out.write_text(html, encoding='utf-8')
    print(f'{out.relative_to(HERE.parent.parent)}  {len(html) // 1024} KB')


def steps(key):
    """这个教程的每一步：(短名字, 说明那句话)。出手册的脚本用。"""
    return re.findall(r"\{ name: '((?:[^'\\\\]|\\\\.)*)', say: '((?:[^'\\\\]|\\\\.)*)'", TUTORIALS[key]['js'])


def narration(key):
    """这个教程每一步的旁白（就是画面上贴的那句说明），按步骤顺序。录视频的脚本用。"""
    return re.findall(r"\bsay: '((?:[^'\\\\]|\\\\.)*)'", TUTORIALS[key]['js'])


if __name__ == '__main__':
    for k in TUTORIALS:
        build(k)
