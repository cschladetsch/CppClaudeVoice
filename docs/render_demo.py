"""Renders a hey-computer --text transcript as an animated terminal GIF.

usage: python3 docs/render_demo.py docs/demo.txt docs/demo.gif   (needs Pillow and the JetBrains Mono font)
Lines starting with '> ' are typed out; everything else appears at once.
"""
import sys, textwrap
from PIL import Image, ImageDraw, ImageFont

W, H = 960, 560
PAD, LINE = 18, 24
FONT = ImageFont.truetype('/usr/share/fonts/truetype/jetbrains-mono/JetBrainsMono-Regular.ttf', 16)
BOLD = ImageFont.truetype('/usr/share/fonts/truetype/jetbrains-mono/JetBrainsMono-Bold.ttf', 16)
BG, BAR, FG, DIM = (24, 26, 33), (40, 43, 54), (220, 223, 228), (120, 126, 140)
COLORS = {'Computer:': (97, 214, 214), 'DeepSeek:': (152, 195, 121), 'Anthropic:': (229, 192, 123), 'You:': (198, 160, 246)}
COLS = (W - 2 * PAD) // 10 + 2
ROWS = (H - 40 - 2 * PAD) // LINE

def style(line):
    for k, c in COLORS.items():
        if line.startswith(k):
            return [(k, c, BOLD), (line[len(k):], FG, FONT)]
    if line.startswith('[') or line.startswith('Text mode'):
        return [(line, DIM, FONT)]
    if line.startswith('> '):
        return [('> ', (230, 120, 120), BOLD), (line[2:], FG, FONT)]
    return [(line, FG, FONT)]

def frame(lines, cursor=False):
    img = Image.new('RGB', (W, H), BG)
    d = ImageDraw.Draw(img)
    d.rectangle([0, 0, W, 36], fill=BAR)
    for i, c in enumerate([(255, 95, 86), (255, 189, 46), (39, 201, 63)]):
        d.ellipse([16 + i * 22, 12, 28 + i * 22, 24], fill=c)
    d.text((W // 2, 18), 'hey-computer  —  "Hey Computer"', fill=DIM, font=FONT, anchor='mm')
    shown = lines[-ROWS:]
    y = 40 + PAD
    for n, line in enumerate(shown):
        x = PAD
        for text, color, font in style(line):
            d.text((x, y), text, fill=color, font=font)
            x += d.textlength(text, font=font)
        if cursor and n == len(shown) - 1:
            d.rectangle([x + 1, y + 2, x + 9, y + 19], fill=FG)
        y += LINE
    return img

def wrap(line):
    return textwrap.wrap(line, COLS, subsequent_indent='  ') or ['']

def main(src, out):
    raw = [l.rstrip('\n') for l in open(src, encoding='utf-8-sig')]
    frames, durations, screen = [], [], []
    def add(img, ms):
        frames.append(img); durations.append(ms)
    add(frame(screen, True), 600)
    for line in raw:
        if line.startswith('> '):
            typed = '> '
            for ch in line[2:]:
                typed += ch
                add(frame(screen + [typed], True), 45)
            add(frame(screen + [typed], True), 350)
            screen.append(typed)
        else:
            screen.extend(wrap(line))
            add(frame(screen, False), 900 if line.startswith(('Computer:', 'DeepSeek:', 'Anthropic:')) else 250)
    add(frame(screen, True), 3500)
    pal = [f.convert('P', palette=Image.ADAPTIVE, colors=64) for f in frames]
    pal[0].save(out, save_all=True, append_images=pal[1:], duration=durations, loop=0, optimize=True, disposal=1)
    print(out, len(frames), 'frames')

main(sys.argv[1], sys.argv[2])
