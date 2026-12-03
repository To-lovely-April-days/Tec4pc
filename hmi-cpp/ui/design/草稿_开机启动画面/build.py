#!/usr/bin/env python3
# 样稿：开机启动画面。公司名十二个字从上面掉下来（不按顺序），落地弹一下，然后自己翻一圈；
# 全部落定以后下面淡出「合成工作站」、五根起伏的小柱子（加载动画）和「正在启动」。字落定以后上面弹出客户的 logo（先出 logo 的话字会从它身上穿过去，乱）（logo.png，用户 2026-12-03 给的）。
# 颜色全跟 logo 走：红 #E60012、暖黑 #231815（从 logo 图上取的），不用界面里那套蓝。
#   python3 build.py → 启动动画.html（双击看，会动；点一下重播）+ 四张定格图
# 只用了「往下移、压扁再放开」两种变化：这两样 LVGL 里都做得出来（翻一圈 = 横向压到 0 再放开），
# 不靠浏览器才有的三维效果，免得样稿好看、屏上做不出。
import base64, pathlib, subprocess
HERE = pathlib.Path(__file__).resolve().parent
NAME = '上海霍桐实验仪器有限公司'
ORDER = [5, 0, 9, 3, 11, 7, 1, 10, 4, 8, 2, 6]      # 第几个落下来的是哪个字（写死：每次开机一个样，不闪）
T0 = 0.15                                             # 白屏停这一下字才开始落
GAP, FALL, FLIP = 0.11, 0.62, 0.50                   # 相邻两个字隔多久开始落、落多久、翻多久（秒）
SIZE, PITCH = 52, 68
X0 = (1280 - PITCH * len(NAME)) // 2
END = T0 + GAP * (len(NAME) - 1) + FALL + FLIP             # 最后一个字翻完的时刻

LOGO = base64.b64encode((HERE / 'logo.png').read_bytes()).decode()

ALL = END + 1.2                                       # 小柱子和「正在启动」也出来了的时刻；之后柱子一直动到连上核心

def html(freeze=None):
    spans = []
    for k, i in enumerate(ORDER):
        d = T0 + k * GAP
        spans.append(f'<span class="c" style="left:{X0 + PITCH * i}px;animation-delay:{d:.2f}s"><i style="animation-delay:{d + FALL:.2f}s">{NAME[i]}</i></span>')
    js = (f'document.getAnimations().forEach(a=>{{a.pause();a.currentTime={int(freeze * 1000)}}});' if freeze is not None else
          'document.body.onclick=()=>{const s=document.getElementById("s");const n=s.cloneNode(true);s.replaceWith(n)};')
    return f'''<!doctype html><html lang="zh-CN"><head><meta charset="utf-8"><title>样稿 · 开机启动动画</title><style>
body{{margin:0;background:#fff}}
#s{{position:relative;width:1280px;height:720px;overflow:hidden;background:#fff;font-family:'PingFang SC','Microsoft YaHei UI',sans-serif;-webkit-font-smoothing:antialiased}}
.logo{{position:absolute;left:{(1280 - 304) // 2}px;top:92px;width:304px;height:210px;animation:logo .55s cubic-bezier(.2,.9,.3,1.2) {END - .15:.2f}s both}}
@keyframes logo{{from{{opacity:0;transform:scale(.82)}}to{{opacity:1;transform:none}}}}
.c{{position:absolute;top:372px;width:{PITCH}px;text-align:center;font-size:{SIZE}px;font-weight:700;color:#231815;animation:fall {FALL}s cubic-bezier(.5,0,.9,.6) both}}
/* 落和翻分在里外两层上：两样都是改 transform，放在同一层后一个会把前一个盖掉 */
.c i{{display:block;font-style:normal;animation:flip {FLIP}s ease-in-out both}}
/* 落：加速掉到底，弹起一小下再落稳 */
@keyframes fall{{0%{{transform:translateY(-470px)}}62%{{transform:translateY(0)}}80%{{transform:translateY(-26px)}}100%{{transform:translateY(0)}}}}
/* 翻：横向压成一条线再放开，中间那一下换成 logo 的红色，看着像翻过一面 */
@keyframes flip{{0%{{transform:scaleX(1);color:#231815}}50%{{transform:scaleX(0);color:#E60012}}100%{{transform:scaleX(1);color:#231815}}}}
.load{{position:absolute;left:0;top:566px;width:1280px;height:40px;display:flex;justify-content:center;align-items:center;opacity:0;animation:in .5s ease-out {END + .65:.2f}s both}}
/* 加载动画（样稿「加载样式」里的 D）：五根小柱子高低起伏，中间一根红的。等核心的时候一直动 */
.load i{{width:8px;height:40px;margin:0 5px;border-radius:4px;background:#231815;animation:bars 1s ease-in-out infinite}}
.load i:nth-child(2){{animation-delay:.12s}}.load i:nth-child(3){{animation-delay:.24s;background:#E60012}}.load i:nth-child(4){{animation-delay:.36s}}.load i:nth-child(5){{animation-delay:.48s}}
@keyframes bars{{0%,100%{{transform:scaleY(.3)}}50%{{transform:scaleY(1)}}}}
.tip{{position:absolute;left:0;top:632px;width:1280px;text-align:center;font-size:18px;letter-spacing:1px;color:#6B6460;opacity:0;animation:in .5s ease-out {END + .8:.2f}s both}}
.sub{{position:absolute;left:0;width:1280px;text-align:center;opacity:0;animation:in .5s ease-out {END + .4:.2f}s both}}
.bar{{position:absolute;left:608px;top:462px;width:64px;height:4px;border-radius:2px;background:#E60012;transform-origin:center;animation:bar .4s ease-out {END + .3:.2f}s both}}
@keyframes bar{{from{{transform:scaleX(0)}}to{{transform:none}}}}
.sub{{top:488px;font-size:22px;font-weight:600;letter-spacing:8px;color:#231815}}
@keyframes in{{from{{opacity:0;transform:translateY(10px)}}to{{opacity:1;transform:none}}}}
</style></head><body><div id="s"><img class="logo" alt="" src="data:image/png;base64,{LOGO}">{''.join(spans)}<div class="bar"></div><div class="sub">合成工作站</div><div class="load"><i></i><i></i><i></i><i></i><i></i></div><div class="tip">正在启动，请稍候</div></div><script>{js}</script></body></html>'''

(HERE / '启动动画.html').write_text(html(), encoding='utf-8')
for t in (0.7, 1.5, END + .1, ALL + 1.2):
    h = HERE / '_f.html'; h.write_text(html(t), encoding='utf-8')
    subprocess.run([str(HERE.parents[1] / 'tools' / 'shot'), str(h), str(HERE / f'定格_{t:.2f}s.png'), '1280', '720'], check=True, capture_output=True)
    h.unlink()
print('全程', round(ALL, 2), '秒')
