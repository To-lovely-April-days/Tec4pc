#!/usr/bin/env python3
# 草稿：连不上控制核心（或者跑着跑着断了）时的那一整屏，换成和提示弹窗一样的样子——大的警告图标 + 几行字，下面写怎么办。
# 用户 2026-12-03 看过深色那版说「白底更干净」，所以整屏是白的，靠图标和那一行警告的颜色来分轻重。
# 只是给人看效果的样稿，不参与生成界面代码（ui/gen_all.sh 不认这个目录）。定了以后再去改正式的 NoLink.dc.html。
#   python3 ui/design/草稿_连不上核心/build.py   → 同目录下出 两张 .html；出图用 ui/tools/shot
import pathlib
HERE = pathlib.Path(__file__).resolve().parent
FONT = "'SF Pro Display', 'SF Pro Text', -apple-system, BlinkMacSystemFont, 'PingFang SC', 'Helvetica Neue', 'Microsoft YaHei UI', sans-serif"
TRI = lambda fill, edge, bang: f'<svg width="132" height="124" viewBox="0 0 160 150" style="position:absolute;left:574px;top:{{top}}px;display:block"><path d="M80 14 148 132H12Z" fill="none" stroke="{fill}" stroke-width="22" stroke-linejoin="round" opacity=".28"/><path d="M80 14 148 132H12Z" fill="{fill}" stroke="{edge}" stroke-width="9" stroke-linejoin="round"/><rect x="73" y="52" width="14" height="44" rx="7" fill="{bang}"/><circle cx="80" cy="113" r="8" fill="{bang}"/></svg>'


def row(top, size, weight, color, text, extra=''):
    return f'<div style="position:absolute;left:120px;top:{top}px;width:1040px;text-align:center;white-space:nowrap;font-size:{size}px;font-weight:{weight};color:{color};{extra}">{text}</div>'


def screen(bg, icon, title, main, warn, chip, steps, foot):
    o = [icon.replace('{top}', '70')]
    o.append(row(210, 34, 600, '#14233A', title, 'letter-spacing:1px'))
    o.append(row(266, 22, 500, '#33435A', main))
    y = 308
    if warn:
        o.append(row(y, 18, 600, '#D03A3F', warn)); y += 40
    # 地址、断了多久、正在重连：一条小牌子
    o.append(f'<div style="position:absolute;left:50%;top:{y+6}px;transform:translateX(-50%);height:40px;padding:0 20px;border-radius:10px;background:#F3F6FA;box-shadow:inset 0 0 0 1px #D5DEE9;display:flex;align-items:center;gap:14px;font-size:16px;font-weight:500;color:#33435A;white-space:nowrap">{chip}</div>')
    y += 76
    # 怎么办：一块浅一点的底，三步，带圈的序号
    h = 34 + len(steps) * 40 + 14
    o.append(f'<div style="position:absolute;left:290px;top:{y}px;width:700px;height:{h}px;border-radius:14px;background:#F3F6FA"></div>')
    o.append(f'<div style="position:absolute;left:318px;top:{y+14}px;font-size:15px;font-weight:600;color:#00549E;letter-spacing:2px">怎么办</div>')
    for i, t in enumerate(steps):
        yy = y + 44 + i * 40
        o.append(f'<div style="position:absolute;left:318px;top:{yy}px;width:26px;height:26px;border-radius:50%;box-shadow:inset 0 0 0 1.5px #00549E;color:#00549E;font-size:14px;font-weight:600;display:flex;align-items:center;justify-content:center">{i+1}</div>')
        o.append(f'<div style="position:absolute;left:358px;top:{yy+1}px;width:620px;font-size:17px;color:#1F2A35;white-space:nowrap">{t}</div>')
    o.append(row(668, 14, 400, '#8A97A8', foot))
    return f'''<!doctype html><meta charset="utf-8"><style>body{{margin:0}}</style>
<div style="position:relative;width:1280px;height:720px;overflow:hidden;background:{bg};font-family:{FONT};font-size:15px;line-height:1.3;font-variant-numeric:tabular-nums;-webkit-font-smoothing:antialiased">{''.join(o)}</div>'''


DOT = '<span style="width:8px;height:8px;border-radius:50%;background:{c};display:inline-block"></span>'
SEP = '<span style="opacity:.4">|</span>'
# ① 跑着跑着断了：最要紧。红色。头一句话说清楚「屏看不到了」，第二句提醒「设备不一定停了」
(HERE / '断开了.html').write_text(screen(
    '#FFFFFF', TRI('#E5484D', '#E5484D', '#fff'),
    '和控制核心断开了',
    '这块屏现在读不到数据，也下不了命令',
    '设备不一定停了：釜可能还在加热或制冷，先不要开盖、不要碰釜',
    DOT.format(c='#E5484D') + '127.0.0.1 : 5020' + SEP + '已断开 00:42' + SEP + '<span style="color:#00549E">正在自动重连 · · ·</span>',
    ['等一会儿：程序一直在自己重连，连上了会回到原来那一页',
     '超过 1 分钟还连不上：把触摸屏重启一次，控制核心会跟着一起启动',
     '重启以后还是这一屏：记下上面那行地址和时间，联系售后'],
    '连上以后这一屏自己消失，不用点任何地方'), encoding='utf-8')
# ② 开机还没连上：多半是核心还在启动。黄色，口气轻一点
(HERE / '还没连上.html').write_text(screen(
    '#FFFFFF', TRI('#FFC400', '#1B2633', '#1B2633'),
    '还没连上控制核心',
    '刚开机的话稍等几秒，控制核心正在启动',
    '',
    DOT.format(c='#FFC400') + '127.0.0.1 : 5020' + SEP + '已等待 00:08' + SEP + '<span style="color:#00549E">正在自动重连 · · ·</span>',
    ['等一会儿：连上了会自己进到主界面',
     '超过 1 分钟还连不上：把触摸屏重启一次',
     '重启以后还是这一屏：记下上面那行地址，联系售后'],
    '连上以后这一屏自己消失，不用点任何地方'), encoding='utf-8')
