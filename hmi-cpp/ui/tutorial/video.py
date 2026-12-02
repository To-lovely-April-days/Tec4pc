#!/usr/bin/env python3
# 把教程录成带旁白的视频：python3 ui/tutorial/video.py login [别的教程…]   → ui/tutorial/video/<名字>.mp4
#   旁白 = 画面上每一步那句说明，用这台 Mac 自带的中文语音念（say -v Tingting）；
#   画面 = record 工具（源码 record.swift）在离屏的浏览器里把教程演一遍录下来，每一步等旁白念完再走。
# 先要有：python3 ui/tutorial/build.py 生成的网页；swiftc -O ui/tutorial/record.swift -o ui/tutorial/record
import pathlib, subprocess, sys, tempfile
import build

HERE = pathlib.Path(__file__).resolve().parent
VOICE = 'Tingting'


def spoken(text):
    """念出来的稿子：屏上的记号换成说得出口的话（「」不念；℃ 念摄氏度；rpm 念转每分）。"""
    for a, b in (('「', ''), ('」', ''), ('℃', '摄氏度'), (' rpm', ' 转每分'), ('pH', 'P H'), ('Tr', 'T R'), ('Tj', 'T J'), ('U 盘', '优盘'), ('CSV', 'C S V'), ('USB', 'U S B'), ('＋', '加号')):
        text = text.replace(a, b)
    return text


def make(key):
    t = build.TUTORIALS[key]
    out = HERE / 'video'; out.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory() as d:
        clips = []
        for i, line in enumerate(build.narration(key)):
            # 直接出 AAC（m4a）：录制工具是把旁白原样装进 mp4 的，装进去的要是没压缩的声音（aiff），
            # 多数播放器、微信都放不出声——第一版样片就是这样「有音轨、没声音」
            f = pathlib.Path(d) / f'{i:02d}.m4a'
            subprocess.run(['say', '-v', VOICE, '--file-format=m4af', '--data-format=aac', '-o', str(f), spoken(line)], check=True)
            clips.append(str(f))
        mp4 = out / (pathlib.Path(t['file']).stem + '.mp4')
        r = subprocess.run([str(HERE / 'record'), str(HERE / t['file']), str(mp4), *clips], capture_output=True, text=True)
        print(t['title'], (r.stdout.strip().splitlines() or [r.stderr.strip()[-300:]])[-1])
        return r.returncode


if __name__ == '__main__':
    sys.exit(max(make(k) for k in (sys.argv[1:] or build.TUTORIALS)))
