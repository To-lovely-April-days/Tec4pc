#!/usr/bin/env python3
"""釜体的图全从这里出：釜体本身（写进用到它的那几张设计稿）和贴在它上面的状态图层
（ui/design/FxMain.dc.html 总览那只釜的尺寸、FxCtl.dc.html 设备控制页那只）。

    用法：python3 ui/tools/make_fx.py          # 改完这个脚本跑一遍，再跑 ui/gen_all.sh 重新切图

釜是画出来的，不是照片（2026-12-03 换的，用户定的样子，样稿过程在 ui/design/草稿_搅拌实物/）：
  · 釜体照「统一的釜体样式」（另一台机器的「釜体状态 · 乙」）：一整条圆角的金属盖（左右暗、中间亮）、
    直壁小圆角的玻璃杯、左边一道细长的高光一直伸进料液里、料液中间深两边浅。
  · 釜上装的是我们这台的实物，照用户拍的照片画的：红色散热外壳的搅拌电机 + 米色接头、细轴、小四叶斜桨、
    pH 电极（蓝插头、米色筒身、滚花金属接头、红帽、玻璃管）在左、温度探头在右。
    电机用户嫌粗又嫌高，横向收到 0.78、纵向收到 0.72（STIR_KX / STIR_KY），别按实物比例改回去。

一只釜在界面上是几层叠出来的（见 ui/src/vessel_fx.inc），每层都和釜体同一个框、同一个 viewBox，贴在同一个位置就对齐：
  釜体（待机的样子，不带桨） → 状态层（升温 / 降温 / 超限：夹套那一圈 + 变了色的料液） → 加料 → 桨。
状态层为什么是把玻璃杯里面整个重画一遍：料液的颜色要跟着状态变（用户要的），料液在釜体那张图里，
换不了色，只能上面再盖一张；盖的那张得把泡在料液里的轴和两根探头一起画上，不然它们就被盖没了。
状态层只画盖子以下（盖子以上和釜体一样，不重复画）。

登录页那两只釜没有图层，桨直接画在釜体图里；待机的那只（FxIcon 里的 fx.lgidle）料液淡一些。
"""
import base64, math, pathlib, re

UI = pathlib.Path(__file__).resolve().parent.parent
DESIGN = UI / 'design'
W, H = 303, 675            # 釜体图的格子。老的釜体照片就是这么大，页面上摆它的位置和大小都没动
CX = 147                   # 轴心
TOP = 326                  # 盖子的上沿
GX0, GX1, GY0, GB, GR = 22, 272, 362, 645, 46      # 玻璃杯：左右壁、上沿（盖子的下沿）、杯底、底角的圆弧
SURF = 482                 # 液面
PROP_CY = 618              # 桨在哪个高度
STIR_KX, STIR_KY = 0.78, 0.72
GLASS = f'M{GX0} {GY0}V{GB-GR}a{GR} {GR} 0 0 0 {GR} {GR}H{GX1-GR}a{GR} {GR} 0 0 0 {GR} {-GR}V{GY0}'
JACKET = {'heat': ('#F08A4B', ''), 'cool': ('#19A7B0', ' stroke-dasharray="9 7"'), 'alarm': ('#E5484D', '')}
# 升温时冒的泡，三帧：一帧比一帧高，轮着贴就是在往上冒。超限的泡更多更大，不动（那时候输出已经切了，画面在闪）
BUBBLES = {'heat': ((70, 600, 4), (104, 560, 3), (196, 590, 4.5), (228, 540, 3), (120, 520, 2.4), (182, 505, 2.6)),
           'alarm': ((60, 610, 5), (92, 560, 4), (118, 515, 3), (176, 600, 5.5), (204, 545, 4), (236, 500, 3), (84, 500, 2.6), (222, 598, 3.2), (188, 498, 2.4))}
DROP_X, DROP_TOP = 106, 370          # 加料：滴在 pH 电极和轴中间那一段空的液面上

DEFS = f'''<defs>
<linearGradient id="uliq" x1="0" x2="1"><stop offset="0" stop-color="#BFDFFA"/><stop offset=".5" stop-color="#8FC6F5"/><stop offset="1" stop-color="#B7DAF9"/></linearGradient>
<linearGradient id="uliq_pale" x1="0" x2="1"><stop offset="0" stop-color="#E4F1FC"/><stop offset=".5" stop-color="#D3E7F9"/><stop offset="1" stop-color="#E1EFFC"/></linearGradient>
<linearGradient id="uliq_heat" x1="0" x2="0" y1="0" y2="1"><stop offset="0" stop-color="#A6D1F7"/><stop offset=".45" stop-color="#C9D3EC"/><stop offset="1" stop-color="#F9C29B"/></linearGradient>
<linearGradient id="uliq_cool" x1="0" x2="1"><stop offset="0" stop-color="#C9EEF5"/><stop offset=".5" stop-color="#8FD5E8"/><stop offset="1" stop-color="#C2EAF3"/></linearGradient>
<linearGradient id="uliq_alarm" x1="0" x2="0" y1="0" y2="1"><stop offset="0" stop-color="#F9CFCB"/><stop offset="1" stop-color="#EF8E8A"/></linearGradient>
<linearGradient id="ulid" x1="0" x2="1"><stop offset="0" stop-color="#959EAA"/><stop offset=".22" stop-color="#CDD3DA"/><stop offset=".5" stop-color="#EDF0F3"/><stop offset=".78" stop-color="#C3CAD2"/><stop offset="1" stop-color="#939CA8"/></linearGradient>
<linearGradient id="ustl" x1="0" x2="1"><stop offset="0" stop-color="#8793A1"/><stop offset=".4" stop-color="#C9D0D9"/><stop offset="1" stop-color="#8793A1"/></linearGradient>
<clipPath id="uin"><path d="{GLASS}Z"/></clipPath><clipPath id="utr_in"><rect x="0" y="361" width="{W}" height="320"/></clipPath><clipPath id="utr_up"><rect x="0" y="0" width="{W}" height="{TOP+.5}"/></clipPath>
<clipPath id="ubelow"><rect x="0" y="{GY0}" width="{W}" height="{H-GY0}"/></clipPath>
</defs>'''
# pH 电极和温度探头都是照「pH 在右、温度在左」画的，用户后来要对调，整个左右翻过去
FLIP = f'<g transform="translate({2*CX} 0) scale(-1 1)">'
TR = f'transform="translate(49.5 {TOP}) rotate(-14.3)"'


def stirrer():
    # 搅拌电机，照实物：红色阳极氧化的散热外壳（顶上一圈小孔、一排长条槽、下半截大圆孔）、米色的接头、黑色 O 形圈。
    # 这里按实物比例画（红壳 宽 : 高 ≈ 1 : 2.37），坐标按「脚踩在 y = 299」；摆到盖子上、收窄压矮是 top() 里做的
    x0, x1 = CX - 40, CX + 40           # 红壳左右
    top, seam, red_end = 14, 100, 196   # 红壳顶、上下两截的接缝、红壳底
    o = []
    o.append('''<defs>
<linearGradient id="red" x1="0" x2="1" y1="0" y2="0"><stop offset="0" stop-color="#8E1220"/><stop offset=".16" stop-color="#C41C2E"/><stop offset=".38" stop-color="#E8505C"/><stop offset=".55" stop-color="#D32336"/><stop offset=".85" stop-color="#B01829"/><stop offset="1" stop-color="#7C0F1B"/></linearGradient>
<linearGradient id="peek" x1="0" x2="1" y1="0" y2="0"><stop offset="0" stop-color="#B9AD92"/><stop offset=".2" stop-color="#DDD3BC"/><stop offset=".42" stop-color="#F1EADA"/><stop offset=".7" stop-color="#D9CFB7"/><stop offset="1" stop-color="#A99D82"/></linearGradient>
<linearGradient id="core" x1="0" x2="1" y1="0" y2="0"><stop offset="0" stop-color="#16181C"/><stop offset=".5" stop-color="#C9CED4"/><stop offset="1" stop-color="#16181C"/></linearGradient>
<linearGradient id="plug" x1="0" x2="1" y1="0" y2="0"><stop offset="0" stop-color="#15171A"/><stop offset=".45" stop-color="#4A4F56"/><stop offset="1" stop-color="#15171A"/></linearGradient>
</defs>''')
    # 顶上的航空插头
    o.append(f'<rect x="{CX-9}" y="0" width="18" height="10" rx="2" fill="url(#plug)"/><rect x="{CX-12}" y="8" width="24" height="7" rx="1.5" fill="#C9CED4" stroke="#8D949C" stroke-width=".8"/>')
    # 红壳
    o.append(f'<rect x="{x0}" y="{top}" width="80" height="{red_end-top}" rx="5" fill="url(#red)"/>')
    o.append(f'<rect x="{x0}" y="{red_end-6}" width="80" height="6" fill="url(#red)"/>')
    # 顶上一圈小圆孔
    for i, x in enumerate((-30, -17, -4, 9, 22, 33)):
        o.append(f'<circle cx="{CX+x}" cy="{top+13}" r="{2.3 if abs(x) < 28 else 1.6}" fill="#2A0A0E"/>')
    # 长条散热槽：槽里看得见里面的电机（黑底 + 一道亮的）。越靠边越窄，是圆筒转过去的样子
    for x, w in ((-31, 3.2), (-18, 5.4), (-3, 6.4), (12, 5.6), (26, 3.6)):
        o.append(f'<rect x="{CX+x-w/2}" y="{top+34}" width="{w}" height="46" rx="{w/2}" fill="#1A1C20"/>')
        o.append(f'<rect x="{CX+x-w/2+w*.22}" y="{top+38}" width="{w*.5}" height="38" rx="{w*.25}" fill="url(#core)" opacity=".85"/>')
    # 上下两截的接缝
    o.append(f'<path d="M{x0} {seam}H{x1}" stroke="#7C0F1B" stroke-width="1.2"/><path d="M{x0} {seam+1.4}H{x1}" stroke="#F0707A" stroke-width=".6" opacity=".6"/>')
    # 下半截的大圆孔：正面两个，左边转过去的两个只露半边
    for cy in (seam + 32, seam + 60):
        o.append(f'<circle cx="{CX+14}" cy="{cy}" r="7.4" fill="#5E0C16"/><circle cx="{CX+14}" cy="{cy}" r="7.4" fill="none" stroke="#F0707A" stroke-width=".9" opacity=".7"/><circle cx="{CX+15}" cy="{cy+1}" r="4.6" fill="#1D0A0D"/>')
        o.append(f'<ellipse cx="{CX-32}" cy="{cy-4}" rx="3.2" ry="7" fill="#4A0A12"/>')
    # 米色接头：一截圆柱、收成锥、两级台阶，台阶上一道黑色 O 形圈，插进盖子的磨口里
    y = red_end
    o.append(f'<path d="M{x0} {y}H{x1}V{y+34}L{CX+17} {y+58}H{CX-17}L{x0} {y+34}Z" fill="url(#peek)"/>')
    o.append(f'<path d="M{x0} {y+34}H{x1}" stroke="#A99D82" stroke-width=".8" opacity=".7"/>')
    o.append(f'<rect x="{CX-15}" y="{y+58}" width="30" height="16" fill="url(#peek)"/><path d="M{CX-15} {y+58}H{CX+15}" stroke="#A99D82" stroke-width=".8"/>')
    o.append(f'<path d="M{CX-12} {y+74}H{CX+12}L{CX+10} 299H{CX-10}Z" fill="url(#peek)"/><path d="M{CX-15} {y+74}H{CX+15}" stroke="#A99D82" stroke-width=".8"/>')
    o.append(f'<rect x="{CX-13}" y="{y+79}" width="26" height="4.4" rx="2.2" fill="#17181B"/>')
    return ''.join(o)


def ph_probe(dy=0, part=None):
    # pH 电极，照实物：顶上蓝色插头、米色的筒身（上面印着字）、一截滚花的金属接头、红色的帽、下面是玻璃电极。
    # part：'in' 只要泡在釜里的那一截，'up' 只要盖子以上的，不给就是整根。坐标是按盖子上沿在 299 画的，dy 是整根往下挪多少
    ox, oy, ang = 260.7, 299, 11.9
    o = [f'''<defs>
<linearGradient id="phb" x1="0" x2="1"><stop offset="0" stop-color="#B5AA90"/><stop offset=".3" stop-color="#EDE6D4"/><stop offset=".6" stop-color="#DDD4BE"/><stop offset="1" stop-color="#A39880"/></linearGradient>
<linearGradient id="phm" x1="0" x2="1"><stop offset="0" stop-color="#6E757D"/><stop offset=".35" stop-color="#E4E8EC"/><stop offset=".65" stop-color="#AEB5BC"/><stop offset="1" stop-color="#5F666E"/></linearGradient>
<linearGradient id="phr" x1="0" x2="1"><stop offset="0" stop-color="#8E1220"/><stop offset=".35" stop-color="#E8505C"/><stop offset="1" stop-color="#8E1220"/></linearGradient>
<linearGradient id="phu" x1="0" x2="1"><stop offset="0" stop-color="#0F4E96"/><stop offset=".35" stop-color="#3FA0F2"/><stop offset="1" stop-color="#0F4E96"/></linearGradient>
<linearGradient id="phg" x1="0" x2="1"><stop offset="0" stop-color="#B9C8D4"/><stop offset=".35" stop-color="#F6FAFC"/><stop offset=".7" stop-color="#DDE7EE"/><stop offset="1" stop-color="#A9B9C6"/></linearGradient>
<clipPath id="ph_up"><rect x="0" y="0" width="{W}" height="299.5"/></clipPath><clipPath id="ph_in"><rect x="0" y="{361-dy}" width="{W}" height="320"/></clipPath>
</defs>''']
    t = f'transform="translate({ox} {oy}) rotate({ang})"'
    # 釜里的玻璃电极：管子、里面一根参比丝、尖上的小球泡
    o.append(f'<g clip-path="url(#ph_in)"><g {t}><rect x="-5.5" y="40" width="11" height="236" rx="5.5" fill="url(#phg)" stroke="#8496A5" stroke-width=".8"/>'
             f'<path d="M0 60V252" stroke="#9AA7B3" stroke-width="1.2"/><rect x="-2.2" y="236" width="4.4" height="18" rx="1" fill="#C3CCD4"/>'
             f'<ellipse cx="0" cy="275" rx="7.4" ry="6.6" fill="#EAF4FB" stroke="#8496A5" stroke-width=".8"/><ellipse cx="-2" cy="273" rx="2.2" ry="1.6" fill="#fff"/></g></g>')
    # 盖子以上（顶上那根黑线用户说不要，2026-12-03 去掉了）：蓝插头 → 米色筒身 → 金属接头 → 红帽 → 露出来的一小截玻璃
    o.append(f'<g clip-path="url(#ph_up)"><g {t}>'
             f'<rect x="-5.5" y="-14" width="11" height="20" fill="url(#phg)" stroke="#8496A5" stroke-width=".8"/>'
             f'<rect x="-8" y="-30" width="16" height="17" rx="2" fill="url(#phr)"/><path d="M-8 -24H8M-8 -19H8" stroke="#7C0F1B" stroke-width=".7"/>'
             f'<rect x="-5.5" y="-52" width="11" height="22" fill="url(#phm)"/><rect x="-6.5" y="-46" width="13" height="10" rx="1" fill="url(#phm)"/>'
             + ''.join(f'<path d="M{x} -46V-36" stroke="#59606A" stroke-width=".5"/>' for x in (-4.5, -2.5, -.5, 1.5, 3.5, 5.5)) +
             f'<rect x="-10" y="-100" width="20" height="48" rx="2.5" fill="url(#phb)" stroke="#9A8F78" stroke-width=".6"/>'
             f'<path d="M-3 -88V-66M0 -86V-70M3 -84V-74" stroke="#8C836F" stroke-width=".8" opacity=".75"/>'
             f'<rect x="-7.5" y="-114" width="15" height="15" rx="2" fill="url(#phu)"/><rect x="-8.5" y="-106" width="17" height="4.5" rx="1" fill="#17181B"/>'
             f'<rect x="-4.5" y="-118" width="9" height="5" rx="1.5" fill="#17181B"/>'
             f'</g></g>')
    keep = o if part is None else [o[0], o[1 if part == 'in' else 2]]
    return f'<g transform="translate(0 {dy})">' + ''.join(keep) + '</g>'


def impeller(deg, r=21, cy=PROP_CY):
    # 小四叶斜桨，侧着看。绕竖轴转：每片叶子按转到的角度算出左右伸多远、朝不朝着人
    o = []
    blades = []
    for k in range(4):
        a = math.radians(deg + k * 90)
        blades.append((math.sin(a), math.cos(a)))
    for z, c in sorted(blades):                     # 远的先画
        tip, root = r * c, 3.2 * c
        lean = 5.5 * z                              # 斜叶：朝着人的那片看得出是斜的
        shade = '#EEF2F5' if z > 0 else '#B4BCC5'
        pts = [(CX + root - lean * .3, cy - 5), (CX + tip - lean, cy - 5), (CX + tip + lean, cy + 5), (CX + root + lean * .3, cy + 5)]
        o.append('<path d="M' + 'L'.join(f'{x:.1f} {y:.1f}' for x, y in pts) + f'Z" fill="{shade}" stroke="#7E8791" stroke-width=".9" stroke-linejoin="round"/>')
    o.append(f'<rect x="{CX-4.5}" y="{cy-7}" width="9" height="14" rx="2" fill="#D5DAE0" stroke="#7E8791" stroke-width=".9"/>')
    return ''.join(o)


def cup(state=None, frame=0, pale=False):
    """玻璃杯和它里面的东西（不带桨）：夹套、玻璃、料液、泡、轴、两根探头泡在里面的那一截、描边和高光"""
    o = []
    if state in JACKET:
        c, dash = JACKET[state]; jr = GR + 7
        if state == 'cool': dash += ' stroke-dashoffset="%g"' % (-frame * 16 / 3.0)       # 虚线三帧轮着走，看着像在流
        o.append(f'<path d="M{GX0-7} 468V{GB-GR}a{jr} {jr} 0 0 0 {jr} {jr}H{GX1+7-jr}a{jr} {jr} 0 0 0 {jr} {-jr}V468" fill="none" stroke="{c}" stroke-width="12" stroke-linecap="round"{dash}/>')
    liq = 'uliq_' + state if state in JACKET else 'uliq_pale' if pale else 'uliq'
    bub = ''
    for i, (x, y, r) in enumerate(BUBBLES.get(state, ())):
        if state == 'heat':                     # 每个泡各自往上走，走到液面就从原地再来
            y = y - frame * (y - SURF - 8) / 3.0 * (0.55 + 0.15 * (i % 3))
        bub += f'<circle cx="{x}" cy="{y:.1f}" r="{r}" fill="#fff" opacity=".7"/>'
    o.append(f'<path d="{GLASS}Z" fill="#EEF3F8"/><g clip-path="url(#uin)"><rect x="0" y="{SURF}" width="{W}" height="200" fill="url(#{liq})"/>{bub}</g>')
    o.append(f'<rect x="{CX-2.6}" y="361" width="5.2" height="{PROP_CY-360}" fill="url(#ustl)"/>')
    o.append(FLIP + f'<g clip-path="url(#utr_in)"><g {TR}><rect x="-2.8" y="20" width="5.6" height="236" rx="2.8" fill="url(#ustl)"/></g></g></g>')
    o.append(FLIP + ph_probe(TOP - 299, 'in') + '</g>')
    o.append(f'<path d="{GLASS}" fill="none" stroke="{"#E5484D" if state == "alarm" else "#B7C2CE"}" stroke-width="2.6" stroke-linejoin="round"/>')
    o.append('<path d="M40 384V566" stroke="#fff" stroke-width="3.6" stroke-linecap="round" opacity=".85"/>')
    return ''.join(o)


def top():
    """盖子和盖子上面的：盖子、温度探头的头、搅拌电机、pH 电极露在外面的那一截"""
    o = [f'<rect x="7" y="{TOP}" width="280" height="36" rx="8" fill="url(#ulid)"/>']
    o.append(FLIP + f'<g clip-path="url(#utr_up)"><g {TR}><rect x="-2.8" y="-46" width="5.6" height="52" fill="url(#ustl)"/><rect x="-5.5" y="-56" width="11" height="12" rx="1.5" fill="#DDE2E9" stroke="#8F9BAB" stroke-width=".7"/>'
             f'<rect x="-11" y="-104" width="22" height="49" rx="3" fill="url(#ustl)"/><ellipse cx="0" cy="-103" rx="11" ry="3.4" fill="#D9DFE7" stroke="#8F9BAB" stroke-width=".7"/></g></g></g>')
    o.append(f'<g transform="translate({CX*(1-STIR_KX):.2f} {TOP-299*STIR_KY:.2f}) scale({STIR_KX} {STIR_KY})">{stirrer()}</g>')
    o.append(FLIP + ph_probe(TOP - 299, 'up') + '</g>')
    return ''.join(o)


def vessel(prop=False, pale=False):
    """整只釜（待机的样子），一张独立的 SVG，写进设计稿里当图用"""
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" width="{W}" height="{H}">{DEFS}'
            f'{cup(None, 0, pale)}{impeller(20) if prop else ""}{top()}</svg>')


def state_layer(state, frame):
    return f'{DEFS}<g clip-path="url(#ubelow)">{cup(state, frame)}</g>'


def dose(i):
    y = DROP_TOP + (SURF - DROP_TOP) * i / 4.0
    rx = 10 + i * 12                              # 上一滴荡开的那圈，越荡越大越淡
    return ('<circle cx="%d" cy="%g" r="6.4" fill="#2F86CC" opacity="0.9"></circle>'
            '<ellipse cx="%d" cy="%d" rx="%g" ry="%g" fill="none" stroke="#2F86CC" stroke-width="3.2" opacity="%g"></ellipse>'
            % (DROP_X, y, DROP_X, SURF, rx, rx * 0.3, 0.75 - i * 0.17))


def page(title, tag, w, h, per_row, pitch_x, pitch_y, part=slice(None)):
    items = [('fx.%s.stir%d' % (tag, i), impeller(i * 15)) for i in range(6)]
    items += [('fx.%s.heat%d' % (tag, i), state_layer('heat', i)) for i in range(3)]
    items += [('fx.%s.cool%d' % (tag, i), state_layer('cool', i)) for i in range(3)]
    items.append(('fx.%s.alarm' % tag, state_layer('alarm', 0)))
    items += [('fx.%s.dose%d' % (tag, i), dose(i)) for i in range(4)]
    items = items[part]
    body = []
    for n, (did, inner) in enumerate(items):
        # 整排往里挪 6 px，彼此也离开 6 px 以上：切图是按元素的框往外多裁 2 px 的，
        # 贴着页面边的那一张会把页面外面裁进来，出来的图四周带一圈黑（踩过）
        x, y = 6 + (n % per_row) * pitch_x, 6 + (n // per_row) * pitch_y
        body.append('<svg data-id="%s" width="%g" height="%g" viewBox="0 0 %d %d" fill="none" '
                    'style="position:absolute;left:%dpx;top:%dpx;display:block">%s</svg>' % (did, w, h, W, H, x, y, inner))
    return """<!doctype html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<title>%s</title>
<script src="./support.js"></script>
</head>
<body>
<x-dc>
<helmet>
<style>
body{margin:0}
</style>
</helmet>
<div style="position: relative; width: 1280px; height: 720px; overflow: hidden; background: #FFFFFF">%s</div>
</x-dc>
<script type="text/x-dc" data-dc-script data-props='{"$preview":{"width":1280,"height":720}}'>
class Component extends DCLogic {
renderVals() {
return {};
}
}
</script>
</body>
</html>
""" % (title, ''.join(body))




def put(name, ids, svg):
    """把釜体图写进一张设计稿：ids 是图的 data-id；没有 data-id 的（结晶那两张片段稿里垫在后面的）按 alt 找"""
    p = DESIGN / f'{name}.dc.html'
    s = p.read_text(encoding='utf-8')
    uri = 'data:image/svg+xml;base64,' + base64.b64encode(svg.encode()).decode()
    n = 0
    def one(m):
        nonlocal n
        tag = m.group(0)
        did = re.search(r'data-id="([^"]+)"', tag)
        if (did.group(1) if did else None) not in ids: return tag
        n += 1
        return re.sub(r'src="data:image/[^"]+"', 'src="' + uri + '"', tag)
    s = re.sub(r'<img alt="反应釜[^"]*"[^>]*>', one, s)
    assert n == len(ids), (name, n, ids)
    p.write_text(s, encoding='utf-8')


# 两张稿里贴图的宽高 = 两页上釜体图的宽高（Main 是 123×275，Ctl 是 152×339），一行摆几个按 1280 宽排得下算
(DESIGN / 'FxMain.dc.html').write_text(page('釜体状态贴图 · 总览尺寸', 'm', 123, 275, 9, 129, 290), encoding='utf-8')
# 设备控制页那只大，一页（720 高）只摆得下两排 16 张，一共 17 张，多出来的放第二页
(DESIGN / 'FxCtl.dc.html').write_text(page('釜体状态贴图 · 设备控制尺寸', 'c', 152, 339, 8, 158, 345, slice(0, 16)), encoding='utf-8')
(DESIGN / 'FxCtl2.dc.html').write_text(page('釜体状态贴图 · 设备控制尺寸（续）', 'c', 152, 339, 8, 158, 345, slice(16, None)), encoding='utf-8')
bare = vessel()
put('Main', ['main.1.vessel', 'main.2.vessel'], bare)
for name in ('Ctl', 'Ctl_2'): put(name, ['ctl.vessel'], bare)
for name in ('CryEditPart', 'CryViewPart'): put(name, [None], bare)
put('Login', ['lg.v1', 'lg.v2'], vessel(prop=True))
put('FxIcon', ['fx.lgidle'], vessel(prop=True, pale=True))
print('写出 FxMain / FxCtl / FxCtl2 三张贴图稿，釜体图写进 Main、Ctl、Ctl_2、CryEditPart、CryViewPart、Login、FxIcon')
