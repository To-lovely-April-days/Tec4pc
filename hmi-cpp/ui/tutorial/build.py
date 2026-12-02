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


def screen(name):
    """从设计稿里取出那一整块 1280×720 的画面（<x-dc> 里除去 helmet 和注释剩下的那个 div）。"""
    s = (DESIGN / f'{name}.dc.html').read_text(encoding='utf-8')
    body = s[s.index('<x-dc>') + 6:s.index('</x-dc>')]
    body = re.sub(r'<!--.*?-->', '', body, flags=re.S)
    body = re.sub(r'<helmet>.*?</helmet>', '', body, flags=re.S)
    return body.strip()


# 左边列出来的全部功能点（每个教程页上都是这一份）。file 空着 = 还没做，先占个位置
TOPICS = [('登录', '登录.html'), ('控温', '控温.html'), ('搅拌与照明', ''), ('任务序列', ''), ('趋势曲线', ''), ('安全与报警', ''), ('数据导出', '')]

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
    { name: '打开登录页', say: '开机后先看到登录页。左边两台釜的温度不登录也能看；要操作，先在右边登录。', at: ['Login', 'lg.title', 'left'],
      run: async p => { await p.point('Login', 'lg.title', 900); await p.wait(1800); } },
    { name: '点「账号」', say: '点「账号」这一格，屏上会弹出键盘。', at: ['Login', 'lg.acc.box', 'left'],
      run: async p => { await p.tap('Login', 'lg.acc.box'); p.set({ kb: { title: '账号', text: '', mask: false, max: 20 } }); await p.wait(500); },
      end: s => { s.kb = { title: '账号', text: '', mask: false, max: 20 }; } },
    { name: '输入账号', say: '输入账号名，点「确定」。', at: ['TextDlg', 'tk.title', 'top'],
      run: async p => { await p.wait(500); await p.type('admin'); await p.wait(300); await p.tap('TextDlg', 'tk.k.3.5'); p.set({ acc: 'admin', kb: null }); await p.wait(500); },
      end: s => { s.acc = 'admin'; s.kb = null; } },
    { name: '点「密码」', say: '再点「密码」这一格。', at: ['Login', 'lg.pw.box', 'left'],
      run: async p => { await p.tap('Login', 'lg.pw.box'); p.set({ kb: { title: '密码', text: '', mask: true, max: 32 } }); await p.wait(500); },
      end: s => { s.kb = { title: '密码', text: '', mask: true, max: 32 }; } },
    { name: '输入密码', say: '输入密码，点「确定」。屏上只显示圆点，旁边的人看不到。', at: ['TextDlg', 'tk.title', 'top'],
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
const WATER_CARD = `
<div class="sign">
  <div class="one bad">
    <svg viewBox="0 0 160 150" width="150" height="140" role="img" aria-label="注意">
      <path class="halo" d="M80 14 148 132H12Z" fill="none" stroke="#FFC400" stroke-width="10" stroke-linejoin="round"/>
      <path d="M80 14 148 132H12Z" fill="#FFC400" stroke="#1B2633" stroke-width="9" stroke-linejoin="round"/>
      <rect class="bang" x="73" y="52" width="14" height="44" rx="7" fill="#1B2633"/><circle class="bang" cx="80" cy="113" r="8" fill="#1B2633"/>
    </svg>
    <b>冷却水未接好</b><span>先接好冷水机的水管，打开冷水机</span>
  </div>
  <div class="one ok">
    <svg viewBox="0 0 160 150" width="150" height="140" role="img" aria-label="可以了">
      <circle cx="80" cy="75" r="60" fill="#7AC943"/>
      <path class="tick" d="M50 77 72 99 112 55" fill="none" stroke="#fff" stroke-width="15" stroke-linecap="round" stroke-linejoin="round"/>
    </svg>
    <b>冷却水已接好</b><span>可以开始控温了</span>
  </div>
</div>`;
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
    { name: '输入目标温度', say: '输入要到的温度，这里是 10 ℃，点「应用」。', at: ['KeypadDlg', 'kp.title', 'top'],
      run: async p => { await p.wait(500); await p.keys('10'); await p.wait(500); await p.tap('KeypadDlg', '@kp:ok'); p.set({ target: '10.0', kp: null }); await p.wait(500); },
      end: s => { s.target = '10.0'; s.kp = null; } },
    { name: '开始控温', say: '点右边的圆键开始控温。圆键变绿、写着「控温中」；再点一次就是停止。', at: ['Ctl_2', '@temp.toggle', 'left'],
      run: async p => { await p.tap('Ctl_2', '@temp.toggle'); p.set({ run: true }); await p.wait(1500); },
      end: s => { s.run = true; } },
    { name: '冷却水自动打开', say: '需要制冷时设备自己打开冷却水阀，顶栏变成「冷却水已开」，不用手动开。', at: ['Ctl_2', 'top.water', 'bottom'],
      run: async p => { await p.wait(300); p.set({ water: true }); await p.zoom('Ctl_2', 'top.water', 2600); },
      end: s => { s.water = true; } },
    { name: '温度到位', say: '釜内温度向目标靠拢，到了以后一直保持在目标上。', at: ['Ctl_2', 'ctl.tr.box', 'right'],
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
let state = {}, at = 0, playing = false, run = 0, zoomed = null;      // run：每次重新开始播就加一，老的那一趟看到号变了就自己停

function fit() {
  // 画面按窗口大小整体缩放：左边留给功能点那一栏，上面留给标题
  const narrow = innerWidth <= 860, side = narrow ? 0 : 232;
  const w = Math.max(300, Math.min(1280, innerWidth - 32 - (narrow ? 0 : side + 20), (innerHeight - 84) * 16 / 9));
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
      for (const ch of text) { await p.tap('KeypadDlg', '@kp:key:' + ch, true); cur += ch; p.set({ kp: { text: cur } }); await wait(140); }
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
  x = Math.max(16, Math.min(1280 - w - 16, x)); y = Math.max(16, Math.min(720 - h - 16, y));
  note.style.transform = 'translate(' + x + 'px,' + y + 'px)';
  note.classList.add('on');
}
function chrome() {
  $('#head .of').textContent = '第 ' + (at + 1) + ' 步，共 ' + T.steps.length + ' 步';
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
      await p.wait(450);
      await T.steps[at].run(p);
      // 这一步演完：把画面对到「做完以后」的样子（脚本里中途改的和 end 写的万一不一致，以 end 为准）
      state = stateBefore(at + 1); render();
      if (at === T.steps.length - 1) break;
      note.classList.remove('on');
      await p.wait(450);
      at++; chrome();
    }
    // 演完停一会儿，从头再来：页面上没有播放键，放着就一直循环；想看哪一步点左边
    finger.style.opacity = 0;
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
  if (h >= 1) go(h - 1, false); else go(0, true);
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
      <div id="spot"></div><div id="note"><span class="n"></span><span class="t"></span></div><div id="ring"></div><div id="finger"><i></i></div>
    </div></div>
  </div>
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


if __name__ == '__main__':
    for k in TUTORIALS:
        build(k)
