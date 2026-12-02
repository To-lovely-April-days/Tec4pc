#!/usr/bin/env python3
# 图文手册（PDF）：python3 ui/tutorial/manual.py            → ui/tutorial/manual/合成工作站使用手册.pdf（整本：封面、目录、八节）
#                   python3 ui/tutorial/manual.py login …    → ui/tutorial/manual/登录.pdf（只出某一节）
#   每一步一张图（教程网页停在那一步、把要点的地方圈出来挂上序号）+ 短名字 + 一句说明，A4 竖版。
#   图和字都来自教程本身（build.py 里每一步的 name / say / doc），界面改了重新生成一遍手册就跟着变。
# 先要有：python3 ui/tutorial/build.py；ui/tools/shot（出图）；swiftc -O ui/tutorial/pdf.swift -o ui/tutorial/pdf
import base64, io, pathlib, subprocess, sys, tempfile
from PIL import Image
import build

HERE = pathlib.Path(__file__).resolve().parent
SHOT = HERE.parent / 'tools' / 'shot'

CSS = '''
/* 霍桐的两个颜色：红 #E00010、暖黑 #201810。页边距在这儿定，pdf 工具那边给的是 0 */
@page{size:A4;margin:0}
*{box-sizing:border-box}
html,body{margin:0;background:#fff;color:#201810;font-family:'PingFang SC','SF Pro Text',-apple-system,'Microsoft YaHei UI',sans-serif;-webkit-print-color-adjust:exact}
.page{width:210mm;height:296.5mm;padding:14mm 16mm 12mm;position:relative;page-break-after:always;overflow:hidden}
.top{display:flex;align-items:baseline;justify-content:space-between;border-bottom:1.5pt solid #201810;padding-bottom:2.5mm;margin-bottom:6mm}
.top b{font-size:11pt;letter-spacing:1.5pt;color:#E00010}.top span{font-size:8.5pt;color:#6B6460}
h1{font-size:22pt;margin:0 0 1.5mm;font-weight:700}
.lead{font-size:10.5pt;line-height:1.7;color:#4A4440;margin:0 0 5mm}
.toc{display:flex;flex-wrap:wrap;gap:1.5mm 5mm;font-size:9.5pt;color:#4A4440;margin:0 0 6mm;padding:3mm 4mm;background:#F6F4F2;border-radius:2mm}
.toc span{display:flex;align-items:center;gap:1.5mm}
.toc i{font-style:normal;width:4.6mm;height:4.6mm;border-radius:50%;border:.8pt solid #E00010;color:#E00010;font-size:7.5pt;font-weight:700;display:flex;align-items:center;justify-content:center}
.step{margin-bottom:7mm;page-break-inside:avoid}
.step .h{display:flex;align-items:center;gap:3mm;margin-bottom:1.6mm}
.step .n{flex:none;width:7.6mm;height:7.6mm;border-radius:50%;background:#E00010;color:#fff;font-size:12pt;font-weight:700;display:flex;align-items:center;justify-content:center}
.step .t{font-size:13.5pt;font-weight:700}
.step p{margin:0 0 2.6mm 10.6mm;font-size:10.5pt;line-height:1.65;color:#201810}
/* 图和说明文字左边对齐、宽 144 mm：一页正好放两步，第一页带着标题和步骤一览也放得下（图再宽第二步就掉出页外了） */
.step img{display:block;width:144mm;margin-left:10.6mm;border:.6pt solid #D8D2CE;border-radius:1.6mm}
/* 封面 */
.cover{padding:22mm 20mm;display:flex;flex-direction:column}
.cover .mark{font-size:20pt;font-weight:700;letter-spacing:3pt;color:#E00010}
.cover .ct{margin-top:78mm;border-left:3pt solid #E00010;padding-left:8mm}
.cover .ct small{font-size:10pt;letter-spacing:3pt;color:#8A827C}
.cover .ct h1{font-size:40pt;line-height:1.25;margin:3mm 0 5mm}
.cover .ct p{font-size:13pt;color:#4A4440;margin:0}
.cover .cb{margin-top:auto;display:flex;justify-content:space-between;font-size:10pt;color:#6B6460;border-top:.8pt solid #201810;padding-top:3mm}
/* 目录 */
.contents .row{display:grid;grid-template-columns:9mm 34mm 1fr 10mm;align-items:start;gap:0 3mm;padding:4.2mm 0;border-bottom:.5pt solid #E4DEDA}
.contents i{font-style:normal;width:7mm;height:7mm;border-radius:50%;background:#E00010;color:#fff;font-size:11pt;font-weight:700;display:flex;align-items:center;justify-content:center}
.contents b{font-size:13pt;line-height:7mm}
.contents span{font-size:9.5pt;line-height:1.7;color:#6B6460;padding-top:.8mm}
.contents em{font-style:normal;font-size:11pt;font-weight:600;text-align:right;line-height:7mm}
.foot{position:absolute;left:16mm;right:16mm;bottom:7mm;display:flex;justify-content:space-between;font-size:8pt;color:#8A827C}
'''


def shots(key, d):
    """每一步出一张图：教程网页切到「出手册图」的样子、停在这一步，拍下来缩到 1600 宽。"""
    t = build.TUTORIALS[key]
    src = (HERE / t['file']).read_text(encoding='utf-8')
    assert src.count('\ninit();\n') == 1
    out = []
    for i in range(len(build.steps(key))):
        h = pathlib.Path(d) / f'{i}.html'; png = pathlib.Path(d) / f'{i}.png'
        h.write_text(src.replace('\ninit();\n', f'\ninit(); docShot({i});\n'), encoding='utf-8')
        subprocess.run([str(SHOT), str(h), str(png), '1280', '720'], check=True, capture_output=True)
        im = Image.open(png).convert('RGB').resize((1440, 810), Image.LANCZOS)        # 纸上只占 144 mm 宽，这么多点够 250 dpi
        b = io.BytesIO(); im.save(b, 'JPEG', quality=84)
        out.append(base64.b64encode(b.getvalue()).decode())
    return out


def section(key, imgs, first_page, total_pages, per_page=2):
    """一节的那几页。first_page = 这一节第一页在整本里是第几页（从 1 数）；total_pages = 整本一共几页。"""
    t = build.TUTORIALS[key]; st = build.steps(key); title = t['title']
    blocks = [f'<div class="step"><div class="h"><span class="n">{i + 1}</span><span class="t">{n}</span></div><p>{say}</p><img src="data:image/jpeg;base64,{imgs[i]}" alt=""></div>'
              for i, (n, say) in enumerate(st)]
    pages = [blocks[i:i + per_page] for i in range(0, len(blocks), per_page)]
    toc = ''.join(f'<span><i>{i + 1}</i>{n}</span>' for i, (n, _) in enumerate(st))
    out = []
    for k, pg in enumerate(pages):
        head = f'<h1>{title}</h1><p class="lead">共 {len(st)} 步。每一步的图上用红框圈出了要看的位置，框角上的数字就是步骤号。</p><div class="toc">{toc}</div>' if k == 0 else ''
        out.append(f'<div class="page"><div class="top"><b>HTLAB</b><span>合成工作站 · 使用手册　|　{title}</span></div>{head}{"".join(pg)}'
                   f'<div class="foot"><span>霍桐仪器</span><span>{title}　·　第 {first_page + k} / {total_pages} 页</span></div></div>')
    return out


def pages_of(key, per_page=2):
    return -(-len(build.steps(key)) // per_page)


def write_pdf(html, pdf, d):
    h = pathlib.Path(d) / 'manual.html'
    h.write_text(f'<!doctype html><html lang="zh-CN"><head><meta charset="utf-8"><title>使用手册</title><style>{CSS}</style></head><body>{html}</body></html>', encoding='utf-8')
    r = subprocess.run([str(HERE / 'pdf'), str(h), str(pdf)], capture_output=True, text=True)
    print(pdf.name, r.stdout.strip() or r.stderr.strip()[-300:], pdf.stat().st_size // 1024 if pdf.exists() else 0, 'KB')
    return r.returncode


def make(key):
    """只出一节（改某一节时先看样子用）。"""
    out = HERE / 'manual'; out.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory() as d:
        n = pages_of(key)
        return write_pdf(''.join(section(key, shots(key, d), 1, n)), out / (pathlib.Path(build.TUTORIALS[key]['file']).stem + '.pdf'), d)


def make_all():
    """整本：封面、目录、然后照左边功能点的顺序一节一节排（接线在最前面）。"""
    import datetime
    out = HERE / 'manual'; out.mkdir(exist_ok=True)
    by_title = {t['title']: k for k, t in build.TUTORIALS.items()}
    keys = [by_title[name] for name, f in build.TOPICS if f]
    front = 2                                                  # 封面、目录各一页
    total = front + sum(pages_of(k) for k in keys)
    with tempfile.TemporaryDirectory() as d:
        html = [f'<div class="page cover"><div class="mark">HTLAB</div><div class="ct"><small>USER GUIDE</small><h1>合成工作站<br>使用手册</h1><p>触摸屏操作 · 图文版</p></div>'
                f'<div class="cb"><span>霍桐仪器</span><span>{datetime.date.today():%Y 年 %m 月}</span></div></div>']
        rows, at = [], front + 1
        for i, k in enumerate(keys):
            st = build.steps(k)
            rows.append(f'<div class="row"><i>{i + 1}</i><b>{build.TUTORIALS[k]["title"]}</b><span>{"、".join(n for n, _ in st)}</span><em>{at}</em></div>')
            at += pages_of(k)
        html.append(f'<div class="page"><div class="top"><b>HTLAB</b><span>合成工作站 · 使用手册　|　目录</span></div><h1>目录</h1>'
                    f'<p class="lead">照着从上到下的顺序做一遍，就能把设备用起来。每一节都是一步一张图。</p><div class="contents">{"".join(rows)}</div>'
                    f'<div class="foot"><span>霍桐仪器</span><span>目录　·　第 2 / {total} 页</span></div></div>')
        at = front + 1
        for k in keys:
            html += section(k, shots(k, d), at, total); at += pages_of(k)
            print(' ', build.TUTORIALS[k]['title'], '出图完成')
        return write_pdf(''.join(html), out / '合成工作站使用手册.pdf', d)


if __name__ == '__main__':
    sys.exit(max(make(k) for k in sys.argv[1:]) if sys.argv[1:] else make_all())
