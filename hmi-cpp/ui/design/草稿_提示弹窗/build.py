#!/usr/bin/env python3
# 草稿：程序里的「提示类」弹窗换一种样子——图标 + 几行字直接浮在压暗的画面上，不垫白卡。
# 这只是给人看效果的样稿，不参与生成界面代码（ui/gen_all.sh 不认这个目录）。定了以后再去改正式的 *.dc.html。
#   python3 ui/design/草稿_提示弹窗/build.py   → 同目录下出「提示弹窗_新样式.html」
import pathlib, re, sys
HERE = pathlib.Path(__file__).resolve().parent
DESIGN = HERE.parent


def screen(name):
    s = (DESIGN / f'{name}.dc.html').read_text(encoding='utf-8')
    body = s[s.index('<x-dc>') + 6:s.index('</x-dc>')]
    body = re.sub(r'<!--.*?-->', '', body, flags=re.S)
    return re.sub(r'<helmet>.*?</helmet>', '', body, flags=re.S).strip()


TRI = lambda fill, edge, bang: f'''<svg class="ico" viewBox="0 0 160 150" width="132" height="124"><path class="halo" d="M80 14 148 132H12Z" fill="none" stroke="{fill}" stroke-width="10" stroke-linejoin="round"/><path d="M80 14 148 132H12Z" fill="{fill}" stroke="{edge}" stroke-width="9" stroke-linejoin="round"/><rect class="bang" x="73" y="52" width="14" height="44" rx="7" fill="{bang}"/><circle class="bang" cx="80" cy="113" r="8" fill="{bang}"/></svg>'''
ICON = {
    'danger': TRI('#E5484D', '#fff', '#fff'),
    'warn': TRI('#FFC400', '#1B2633', '#1B2633'),
    'ok': '<svg class="ico" viewBox="0 0 160 150" width="132" height="124"><circle class="halo" cx="80" cy="75" r="60" fill="none" stroke="#7AC943" stroke-width="8"/><circle cx="80" cy="75" r="60" fill="#7AC943"/><path class="tick" d="M50 77 72 99 112 55" fill="none" stroke="#fff" stroke-width="15" stroke-linecap="round" stroke-linejoin="round"/></svg>',
    'no': '<svg class="ico" viewBox="0 0 160 150" width="132" height="124"><circle cx="80" cy="75" r="56" fill="none" stroke="#FFB020" stroke-width="13"/><path d="M41 114 119 36" stroke="#FFB020" stroke-width="13" stroke-linecap="round"/></svg>',
    'ask': '<svg class="ico" viewBox="0 0 160 150" width="132" height="124"><circle cx="80" cy="75" r="60" fill="#3B8FE0"/><path d="M61 60a19 19 0 1 1 28 17c-6 4-9 7-9 15" fill="none" stroke="#fff" stroke-width="13" stroke-linecap="round"/><circle cx="80" cy="112" r="8" fill="#fff"/></svg>',
}

# 每一张：标题（给审稿的人看的）、垫在后面的页面、压暗的颜色、内容
CASES = [
    ('① 安全联锁（停了控温的报警）', '现在是红色表头的白卡。最要紧的一种：要一眼看出「出事了、已经停了」', 'Ctl', 'rgba(74,12,16,.93)', f'''
      {ICON['danger']}
      <b>安全联锁 · 已停止控温</b>
      <span class="main">Tr 超过上限 180.0 ℃（实测 180.6 ℃）</span>
      <span class="meta">通道 1 · 21:57:42 · 第 1 / 2 条</span>
      <div class="lines"><span class="good">条件已恢复：实测 176.2 ℃</span><span>安全层已执行：停止控温，搅拌保持</span><span class="todo">怎么办：检查冷水机的串口线和电源，好了再确认，重新开始降温</span></div>
      <div class="btns"><button class="ghost">全部确认</button><button class="solid red">复位（确认）</button></div>'''),
    ('② 只报警、没停控温', '同一个弹窗的另一种情况（设备通讯中断之类）。黄色，和「已经停了」分得开', 'Ctl', 'rgba(10,20,36,.92)', f'''
      {ICON['warn']}
      <b>设备通讯中断 · 控温照常</b>
      <span class="main">搅拌 · 通道 1 不答话了</span>
      <span class="meta">通道 1 · 21:58:10 · 第 1 / 1 条</span>
      <div class="lines"><span>控温没有受影响，搅拌的状态现在读不到</span><span class="todo">怎么办：看搅拌驱动器的电源和串口线</span></div>
      <div class="btns"><button class="solid amber">知道了（确认）</button></div>'''),
    ('③ 退出程序（要人拿主意的确认）', '现在是蓝色表头的白卡', 'Sys', 'rgba(10,20,36,.92)', f'''
      {ICON['ask']}
      <b>退出界面程序，回到 Windows 桌面？</b>
      <div class="lines"><span class="good">控制核心不退：控温、搅拌、加料照常进行</span><span class="bad">通道 1 正在控温 60.0 ℃ —— 退出后这块屏上看不到了，炉子照常控</span></div>
      <span class="meta">要再看屏，双击桌面上的「HTLAB 多工位反应平台」</span>
      <div class="btns"><button class="ghost">取消</button><button class="solid red">退出界面</button></div>
      <button class="link">连控制核心一起退（两个通道都待机时才能点）</button>'''),
    ('④ 命令被拒（新增）', '现在只在页面角落里写一行红字，容易看漏。改成浮出来两三秒自己消失，点一下也消失', 'Seq', 'rgba(10,20,36,.88)', f'''
      {ICON['no']}
      <b>现在不能开始序列</b>
      <span class="main">通道 1 正在手动控温</span>
      <div class="lines"><span class="todo">先在「设备控制」里停止控温，再开始序列</span></div>
      <span class="meta auto">3 秒后自动消失 · 点任意处关闭</span>'''),
    ('⑤ 做成了（新增）', '现在做成了没有任何提示。浮出对勾，一两秒自己消失', 'Seq', 'rgba(10,20,36,.88)', f'''
      {ICON['ok']}
      <b>修改已应用</b>
      <span class="main">第 2 – 6 步按新的走</span>
      <span class="meta">已记入这一炉的记录</span>
      <span class="meta auto">2 秒后自动消失</span>'''),
    ('⑥ 操作前的提醒（新增，可选）', '比如第一次点控温、要用到制冷时提醒一句。和教程里那张是同一个样子', 'Ctl_2', 'rgba(10,20,36,.92)', f'''
      {ICON['warn']}
      <b>冷却水接好了吗？</b>
      <span class="main">目标 10.0 ℃ 低于室温，要用到制冷</span>
      <div class="lines"><span>没有冷却水就制冷，热量排不出去，设备会报警并停止控温</span></div>
      <div class="btns"><button class="ghost">先不开始</button><button class="solid green">接好了，开始控温</button></div>'''),
]

CSS = '''
:root{--bg:#F3F5F8;--line:#DDE3EB;--ink:#1B2633;--dim:#6B7887}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--ink);font-family:'SF Pro Display','SF Pro Text',-apple-system,BlinkMacSystemFont,'PingFang SC','Helvetica Neue','Microsoft YaHei UI',sans-serif;-webkit-font-smoothing:antialiased}
main{max-width:1320px;margin:0 auto;padding:28px 20px 60px}
h1{font-size:24px;margin:0 0 6px}
.lead{font-size:15px;line-height:1.7;color:#4F5B67;margin:0 0 26px;max-width:900px;text-wrap:pretty}
.grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(520px,1fr));gap:26px 22px}
figure{margin:0}
figcaption{margin-bottom:8px}
figcaption b{font-size:16px;display:block}figcaption span{font-size:13px;color:var(--dim)}
.frame{position:relative;width:100%;aspect-ratio:16/9;border-radius:10px;overflow:hidden;box-shadow:0 0 0 1px var(--line),0 10px 28px rgba(27,38,51,.12);container-type:inline-size}
.stage{position:absolute;left:0;top:0;width:1280px;height:720px;transform-origin:0 0;transform:scale(calc(100cqw / 1280px))}
.stage button{font-family:inherit}
/* ── 以下是弹窗本身：按 1280×720 画的 ── */
.scrim{position:absolute;inset:0;display:flex;flex-direction:column;align-items:center;justify-content:center;gap:10px;text-align:center;color:#fff;padding:0 120px}
.ico{overflow:visible;filter:drop-shadow(0 8px 20px rgba(0,0,0,.35));animation:pop .5s cubic-bezier(.2,.9,.3,1.5) both;margin-bottom:8px}
.halo{transform-origin:80px 88px;animation:halo 1.4s ease-out infinite}
.bang{animation:bang 1.4s ease-in-out infinite}
.tick{stroke-dasharray:100;stroke-dashoffset:100;animation:tick .4s .35s ease-out forwards}
.scrim>b{font-size:32px;font-weight:600;letter-spacing:1px}
.main{font-size:22px;font-weight:500;color:#fff}
.meta{font-size:15px;color:#A9B7C9}
.meta.auto{margin-top:14px;font-size:14px;color:#8FA0B5}
.lines{display:flex;flex-direction:column;gap:8px;margin:8px 0 2px;font-size:17px;line-height:1.5;color:#D5DEEA}
.lines .good{color:#7FE3A8}.lines .good::before{content:'●  ';font-size:12px;vertical-align:2px}
.lines .bad{color:#FF9C9F}.lines .bad::before{content:'●  ';font-size:12px;vertical-align:2px}
.lines .todo{color:#FFD88A}
.btns{display:flex;gap:16px;margin-top:22px}
.btns button{min-width:210px;height:60px;padding:0 28px;border-radius:14px;border:0;font-size:19px;font-weight:600;color:#fff}
.ghost{background:rgba(255,255,255,.10);box-shadow:inset 0 0 0 1.5px rgba(255,255,255,.55)}
.solid.red{background:#E5484D}.solid.amber{background:#FFC400;color:#1B2633!important}.solid.green{background:#19A866}
.link{margin-top:10px;background:none;border:0;color:#8FA0B5;font-size:14px;text-decoration:underline}
@keyframes pop{from{transform:scale(.2);opacity:0}}
@keyframes halo{from{transform:scale(1);opacity:.7}to{transform:scale(1.3);opacity:0}}
@keyframes bang{50%{opacity:.35}}
@keyframes tick{to{stroke-dashoffset:0}}
@media (prefers-reduced-motion:reduce){.ico,.halo,.bang{animation:none}.tick{animation:none;stroke-dashoffset:0}}
'''

LEAD = '''这是样稿，程序还没改。思路：凡是「告诉你一件事 / 问你一句」的弹窗，都改成一个大图标加几行字，直接浮在压暗的画面上，不再垫白色卡片；
颜色和图标分五种——红三角（已经停了）、黄三角（要留意）、蓝问号（要你拿主意）、禁止（现在不能做）、绿对勾（做成了）。
要输入、要挑选的弹窗（数字键盘、文字键盘、语言、步骤类型、通信设置、自动检测、报警记录、改序列的清单）不在这里面：它们里面是一格一格要点的东西，还是得有块底板。'''


def build():
    figs = []
    for title, why, page, scrim, body in CASES:
        figs.append(f'<figure><figcaption><b>{title}</b><span>{why}</span></figcaption><div class="frame"><div class="stage">{screen(page)}<div class="scrim" style="background:{scrim}">{body}</div></div></div></figure>')
    html = f'<!doctype html><html lang="zh-CN"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><title>提示弹窗 · 新样式样稿</title><style>{CSS}</style></head><body><main><h1>提示弹窗 · 新样式样稿</h1><p class="lead">{LEAD}</p><div class="grid">{"".join(figs)}</div></main></body></html>'
    out = HERE / '提示弹窗_新样式.html'
    out.write_text(html, encoding='utf-8')
    print(out.name, len(html) // 1024, 'KB')


if __name__ == '__main__':
    build()
