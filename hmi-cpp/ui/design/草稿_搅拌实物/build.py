#!/usr/bin/env python3
# 草稿：釜上那台搅拌器照实物重画——红色散热外壳、米色（PEEK）接头、细钢轴、小四叶斜桨。
# 只是给人看效果的样稿，不参与生成界面代码（ui/gen_all.sh 不认这个目录）。定了以后再去换正式稿里的釜体图和 Fx*.dc.html 的桨。
#   python3 ui/design/草稿_搅拌实物/build.py   → 同目录下出 釜体_新.svg、对比.html、Ctl.dc.html、Main.dc.html
import base64, io, math, pathlib, re
from PIL import Image
HERE = pathlib.Path(__file__).resolve().parent
DESIGN = HERE.parent
W, H = 303, 675            # 釜体图的格子，和原图一样，换进去不用动页面上的位置


def old_vessel():
    s = (DESIGN / 'Ctl.dc.html').read_text(encoding='utf-8')
    m = re.search(r'<img[^>]*data-id="ctl\.vessel"[^>]*src="data:image/png;base64,([^"]+)"', s)
    return base64.b64decode(m.group(1))


def base_png():
    # 原图上灰色的电机和锥形座抹掉（盖子以上、两根探头之间那一竖条），其余——盖子、探头、液面、轴——原样留着
    im = Image.open(io.BytesIO(old_vessel())).convert('RGBA')
    px = im.load()
    for y in range(0, 299):
        for x in range(100, 200):
            px[x, y] = (0, 0, 0, 0)
    # 右边那根探头换成 pH 电极：盖子以上的灰头抹掉；釜里那一截不用抹，新画的玻璃管比它粗，正好盖住
    for y in range(0, 299):
        for x in range(200, W):
            px[x, y] = (0, 0, 0, 0)
    # 原来的轴画到 627 为止、底下是给大桨留的；新桨小，轴照旧
    b = io.BytesIO(); im.save(b, 'PNG'); return base64.b64encode(b.getvalue()).decode()


CX = 147                   # 原图上那根轴的中心（量出来是 146.5），电机、接头、桨都对着它
def stirrer():
    # 尺寸照实物照片量的比例：红壳 宽 : 高 ≈ 1 : 2.37，米色接头总高 ≈ 红壳宽的 1.2 倍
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


def ph_probe(dy=0):
    # pH 电极，照实物：顶上蓝色插头带一根黑线、米色的筒身（上面印着字）、一截滚花的金属接头、红色的帽、下面是玻璃电极。
    # 位置和斜度跟原图右边那根探头一样（量出来：进盖子的点 (260.7, 299)，往左下斜 11.9°，尖在 y≈570）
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
    return f'<g transform="translate(0 {dy})">' + ''.join(o) + '</g>'


def impeller(deg, r=21, cy=627):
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


def body():
    # 釜体照用户给的那张参考图的样子重画（2026-12-03）：圆底的玻璃筒、粗一点的灰蓝描边、左边一道高光、
    # 米黄色的料液、外面一圈肉粉色的夹套、底下一小截出料口。盖子和左边的温度探头跟着换成同一种平的画法。
    # 盖子、轴、两根探头的位置都照原图，没有挪
    gx0, gx1, gy0, gb, r = 25, 281, 362, 650, 60
    glass = f'M{gx0} {gy0}V{gb-r}a{r} {r} 0 0 0 {r} {r}H{gx1-r}a{r} {r} 0 0 0 {r} {-r}V{gy0}'
    jr, jx0, jx1 = r + 14, gx0 - 14, gx1 + 14
    o = [f'''<defs>
<linearGradient id="gl" x1="0" x2="1"><stop offset="0" stop-color="#F1F4F8"/><stop offset=".5" stop-color="#FFFFFF"/><stop offset="1" stop-color="#EEF2F6"/></linearGradient>
<linearGradient id="liq" x1="0" x2="1"><stop offset="0" stop-color="#F4E6BC"/><stop offset=".55" stop-color="#ECD69E"/><stop offset="1" stop-color="#F3E3B6"/></linearGradient>
<linearGradient id="lid" x1="0" x2="1"><stop offset="0" stop-color="#A9B3C0"/><stop offset=".45" stop-color="#EEF1F5"/><stop offset=".6" stop-color="#DDE2E9"/><stop offset="1" stop-color="#A2ACBA"/></linearGradient>
<linearGradient id="stl" x1="0" x2="1"><stop offset="0" stop-color="#77859A"/><stop offset=".4" stop-color="#C5CDD8"/><stop offset="1" stop-color="#77859A"/></linearGradient>
<clipPath id="in"><path d="{glass}Z"/></clipPath><clipPath id="tr_in"><rect x="0" y="361" width="{W}" height="320"/></clipPath><clipPath id="tr_up"><rect x="0" y="0" width="{W}" height="299.5"/></clipPath>
</defs>''']
    # 夹套、出料口
    o.append(f'<path d="M{jx0} 452V{gb-r}a{jr} {jr} 0 0 0 {jr} {jr}H{jx1-jr}a{jr} {jr} 0 0 0 {jr} {-jr}V452" fill="none" stroke="#F7BDA8" stroke-width="10" stroke-linecap="round"/>')
    o.append(f'<rect x="{CX-9}" y="{gb+6}" width="18" height="20" fill="#fff"/><rect x="{CX-4}" y="{gb+2}" width="8" height="23" rx="1.5" fill="#A9B4C2"/>')
    # 玻璃、料液
    o.append(f'<path d="{glass}Z" fill="url(#gl)"/><g clip-path="url(#in)"><rect x="0" y="478" width="{W}" height="200" fill="url(#liq)"/></g>')
    # 轴和左边的温度探头在釜里的那一截
    o.append(f'<rect x="{CX-2.6}" y="361" width="5.2" height="268" fill="url(#stl)"/>')
    tr = 'transform="translate(49.5 299) rotate(-14.3)"'
    o.append(f'<g clip-path="url(#tr_in)"><g {tr}><rect x="-2.8" y="40" width="5.6" height="232" rx="2.8" fill="url(#stl)"/></g></g>')
    return ''.join(o), glass, tr


def body_front(glass, tr):
    # 画在料液和桨前面的：玻璃的描边和高光、盖子、温度探头露在外面的头
    o = [f'<path d="{glass}" fill="none" stroke="#AAB5C3" stroke-width="5" stroke-linejoin="round"/>',
         '<path d="M46 384V500" stroke="#fff" stroke-width="6" stroke-linecap="round" opacity=".9"/>',
         '<path d="M36 299H258L292 324V352H2V324Z" fill="url(#lid)"/><rect x="2" y="352" width="290" height="10" fill="#5B6373"/>'
         .replace('H258L292', 'H258L292').replace('M36 299H258L292 324V352H2V324Z', 'M38 299H256L290 326V352H4V326Z').replace('x="2" y="352" width="290"', 'x="4" y="352" width="286"'),
         f'<g clip-path="url(#tr_up)"><g {tr}><rect x="-2.8" y="-46" width="5.6" height="52" fill="url(#stl)"/><rect x="-5.5" y="-56" width="11" height="12" rx="1.5" fill="#DDE2E9" stroke="#8F9BAB" stroke-width=".7"/>'
         f'<rect x="-11" y="-104" width="22" height="49" rx="3" fill="url(#stl)"/><ellipse cx="0" cy="-103" rx="11" ry="3.4" fill="#D9DFE7" stroke="#8F9BAB" stroke-width=".7"/></g></g>']
    return ''.join(o)


JACKET = {'heat': ('#F08A4B', ''), 'cool': ('#19A7B0', ' stroke-dasharray="9 7"'), 'alarm': ('#E5484D', '')}


def uni(kind='A', state=None, width=W, deg=20):
    # 「统一的釜体样式」：用户 2026-12-03 给的那张（另一台机器的「釜体状态 · 乙」），放大了对着画的：
    #   盖子是一整条圆角的金属条（左右暗、中间亮），比杯身每边宽出一点，上面没有别的台阶；
    #   杯身直壁、底角的圆弧不大，淡淡的灰蓝底色，细描边；左边一道细长的白色高光，从上面一直伸进料液里；
    #   料液平的液面，中间深、两边浅；夹套贴着杯壁，从液面上面一点包到底。
    # 釜上面装的还是我们自己的：红色搅拌器、小四叶斜桨、pH 电极、温度探头（用户说了桨不要换）
    gx0, gx1, gy0, gb, r = 22, 272, 362, 645, 46
    top = 326                     # 盖子的上沿
    glass = f'M{gx0} {gy0}V{gb-r}a{r} {r} 0 0 0 {r} {r}H{gx1-r}a{r} {r} 0 0 0 {r} {-r}V{gy0}'
    o = [f'''<defs>
<linearGradient id="uliq" x1="0" x2="1"><stop offset="0" stop-color="#BFDFFA"/><stop offset=".5" stop-color="#8FC6F5"/><stop offset="1" stop-color="#B7DAF9"/></linearGradient>
<linearGradient id="ulid" x1="0" x2="1"><stop offset="0" stop-color="#959EAA"/><stop offset=".22" stop-color="#CDD3DA"/><stop offset=".5" stop-color="#EDF0F3"/><stop offset=".78" stop-color="#C3CAD2"/><stop offset="1" stop-color="#939CA8"/></linearGradient>
<linearGradient id="ustl" x1="0" x2="1"><stop offset="0" stop-color="#8793A1"/><stop offset=".4" stop-color="#C9D0D9"/><stop offset="1" stop-color="#8793A1"/></linearGradient>
<linearGradient id="uliq_heat" x1="0" x2="0" y1="0" y2="1"><stop offset="0" stop-color="#A6D1F7"/><stop offset=".45" stop-color="#C9D3EC"/><stop offset="1" stop-color="#F9C29B"/></linearGradient>
<linearGradient id="uliq_cool" x1="0" x2="1"><stop offset="0" stop-color="#C9EEF5"/><stop offset=".5" stop-color="#8FD5E8"/><stop offset="1" stop-color="#C2EAF3"/></linearGradient>
<linearGradient id="uliq_alarm" x1="0" x2="0" y1="0" y2="1"><stop offset="0" stop-color="#F9CFCB"/><stop offset="1" stop-color="#EF8E8A"/></linearGradient>
<clipPath id="uin"><path d="{glass}Z"/></clipPath><clipPath id="utr_in"><rect x="0" y="361" width="{W}" height="320"/></clipPath><clipPath id="utr_up"><rect x="0" y="0" width="{W}" height="{top+.5}"/></clipPath>
</defs>''']
    # 料液跟着状态变（用户 2026-12-03）：升温时从釜底往上泛暖色、冒几个泡；降温时偏冷的青色；超限整杯发红、泡更多
    liq = 'uliq_' + state if state in JACKET else 'uliq'
    dots = {'heat': ((70, 600, 4), (104, 560, 3), (196, 590, 4.5), (228, 540, 3), (120, 520, 2.4), (182, 505, 2.6)),
            'alarm': ((60, 610, 5), (92, 560, 4), (118, 515, 3), (176, 600, 5.5), (204, 545, 4), (236, 500, 3), (84, 500, 2.6), (222, 598, 3.2), (188, 498, 2.4))}.get(state, ())
    bub = ''.join(f'<circle cx="{x}" cy="{y}" r="{rr}" fill="#fff" opacity=".7"/>' for x, y, rr in dots)
    if state in JACKET:
        c, dash = JACKET[state]; jr = r + 7
        o.append(f'<path d="M{gx0-7} 468V{gb-r}a{jr} {jr} 0 0 0 {jr} {jr}H{gx1+7-jr}a{jr} {jr} 0 0 0 {jr} {-jr}V468" fill="none" stroke="{c}" stroke-width="12" stroke-linecap="round"{dash}/>')
    o.append(f'<path d="{glass}Z" fill="#EEF3F8"/><g clip-path="url(#uin)"><rect x="0" y="482" width="{W}" height="200" fill="url(#{liq})"/>{bub}</g>')
    o.append(f'<rect x="{CX-2.6}" y="361" width="5.2" height="258" fill="url(#ustl)"/>')
    # pH 电极和温度探头对调了位置（用户 2026-12-03）：pH 在左、温度在右。两样都是照原来的位置画的，这里整个左右翻过去
    flip = f'<g transform="translate({2*CX} 0) scale(-1 1)">'
    tr = f'transform="translate(49.5 {top}) rotate(-14.3)"'
    o.append(flip + f'<g clip-path="url(#utr_in)"><g {tr}><rect x="-2.8" y="20" width="5.6" height="236" rx="2.8" fill="url(#ustl)"/></g></g></g>')
    o.append(impeller(deg, cy=618))
    o.append(f'<path d="{glass}" fill="none" stroke="{"#E5484D" if state == "alarm" else "#B7C2CE"}" stroke-width="2.6" stroke-linejoin="round"/>')
    o.append('<path d="M40 384V566" stroke="#fff" stroke-width="3.6" stroke-linecap="round" opacity=".85"/>')
    o.append(f'<rect x="7" y="{top}" width="280" height="36" rx="8" fill="url(#ulid)"/>')
    o.append(flip + f'<g clip-path="url(#utr_up)"><g {tr}><rect x="-2.8" y="-46" width="5.6" height="52" fill="url(#ustl)"/><rect x="-5.5" y="-56" width="11" height="12" rx="1.5" fill="#DDE2E9" stroke="#8F9BAB" stroke-width=".7"/>'
             f'<rect x="-11" y="-104" width="22" height="49" rx="3" fill="url(#ustl)"/><ellipse cx="0" cy="-103" rx="11" ry="3.4" fill="#D9DFE7" stroke="#8F9BAB" stroke-width=".7"/></g></g></g>')
    k = 0.78                      # 搅拌器横向收窄的比例：用户嫌红色那截太粗（2026-12-03），高度不动
    ky = 0.72                     # 又嫌太高（同一天）：高度也收，脚还是踩在盖子上。两个方向收得差不多，孔又是圆的了
    o.append(f'<g transform="translate({CX*(1-k):.2f} {top-299*ky:.2f}) scale({k} {ky})">{stirrer()}</g>{flip}{ph_probe(top-299)}</g>')
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" width="{width}" height="{width*H/W:.0f}">' + ''.join(o) + '</svg>')


def vessel_svg(deg=20, base=None):
    b, glass, tr = body()
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" width="{W}" height="{H}">'
            f'{b}{impeller(deg)}{body_front(glass, tr)}{stirrer()}{ph_probe()}</svg>')


def vessel_svg_old(deg=20, base=None):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" viewBox="0 0 {W} {H}" width="{W}" height="{H}">'
            f'<image width="{W}" height="{H}" href="data:image/png;base64,{base}"/>{stirrer()}{ph_probe()}{impeller(deg)}</svg>')


def page(name, ids, svg):
    s = (DESIGN / f'{name}.dc.html').read_text(encoding='utf-8')
    uri = 'data:image/svg+xml;base64,' + base64.b64encode(svg.encode()).decode()
    for i in ids:
        s, n = re.subn(r'(<img[^>]*data-id="' + re.escape(i) + r'"[^>]*src=")data:image/png;base64,[^"]+', lambda m: m.group(1) + uri, s)
        assert n == 1, i
    (HERE / f'{name}.dc.html').write_text(s, encoding='utf-8')


def english(name):
    # 英文界面的样稿：拿程序用的那张词表（ui/assets/lang/strings.tsv）把稿子里的字逐条换掉。
    # 只是看个大概——真机上字太长会自己缩，这里不会
    tab = {}
    for ln in (DESIGN.parent / 'assets/lang/strings.tsv').read_text(encoding='utf-8-sig').splitlines()[1:]:
        c = ln.split('\t')
        if len(c) > 1 and c[1]: tab[c[0]] = c[1]
    s = (HERE / f'{name}.dc.html').read_text(encoding='utf-8')
    miss = set()
    def one(m):
        t = m.group(1).strip()
        if not re.search('[\u4e00-\u9fff]', t): return m.group(0)
        if t not in tab: miss.add(t); return m.group(0)
        return '>' + m.group(1).replace(t, tab[t]) + '<'
    i = s.index('<x-dc>')
    s = s[:i] + re.sub(r'>([^<>]+)<', one, s[i:])
    (HERE / f'{name}_en.dc.html').write_text(s, encoding='utf-8')
    if miss: print(name, '词表里没有：', sorted(miss))


def main():
    svg = uni('A')
    (HERE / '釜体_新.svg').write_text(svg, encoding='utf-8')
    page('Ctl', ['ctl.vessel'], svg)
    page('Main', ['main.1.vessel', 'main.2.vessel'], svg)
    english('Ctl'); english('Main')
    old = base64.b64encode(old_vessel()).decode()
    st = ''.join(f'<figure>{uni("A", k, 136)}<figcaption>{n}</figcaption></figure>' for k, n in ((None, '待机 / 保持'), ('heat', '升温中'), ('cool', '降温中'), ('alarm', '超限 · 联锁')))
    fr = ''.join(f'<figure><svg viewBox="107 598 80 40" width="120" height="60" style="background:#9CCBF5;border-radius:8px">{impeller(d, cy=618)}</svg></figure>' for d in (0, 15, 30, 45, 60, 75))
    (HERE / '对比.html').write_text(f'''<!doctype html><meta charset="utf-8"><title>釜体换成统一样式</title>
<style>body{{margin:0;background:#F3F5F8;font:15px -apple-system,"PingFang SC",sans-serif;color:#1B2633}}
.row{{display:flex;gap:22px;padding:28px 30px;align-items:flex-start}}figure{{margin:0;text-align:center}}figcaption{{margin-top:10px;color:#5B6776}}
.card{{background:#fff;border-radius:16px;padding:22px 26px;box-shadow:0 1px 3px rgba(0,0,0,.08)}}
.g{{display:grid;grid-template-columns:repeat(2,auto);gap:14px 22px}}.f{{display:grid;grid-template-columns:repeat(3,auto);gap:8px;margin-top:6px}}
h3{{margin:0 0 14px;font-size:16px}}h3+p{{margin:-8px 0 12px;color:#5B6776;font-size:13px}}</style>
<div class="row">
<figure class="card"><img src="data:image/png;base64,{old}" width="254" height="566"><figcaption>现在的</figcaption></figure>
<figure class="card">{uni('A', None, 254)}<figcaption>统一釜体 + 我们的搅拌器、桨、pH、温度探头</figcaption></figure>
<div class="card"><h3>状态</h3><div class="g">{st}</div></div>
<div class="card"><h3>桨转起来的六帧</h3><div class="f" style="grid-template-columns:repeat(2,auto)">{fr}</div></div>
</div>''', encoding='utf-8')


main()
