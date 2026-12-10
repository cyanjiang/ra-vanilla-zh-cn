# -*- coding: utf-8 -*-
"""生成红色警戒中文启动器图标：RA 红环 + 中文「中」。"""
import math
from PIL import Image, ImageDraw, ImageFont

S = 1024                      # 超采样画布
C = S // 2
BG      = (17, 18, 22, 255)    # 深炭黑
RED     = (227, 43, 43, 255)   # RA 红
RED_DK  = (139, 20, 20, 255)   # 暗红内圈
RED_HI  = (255, 92, 92, 255)   # 高光
WHITE   = (248, 247, 242, 255)

def octagon(cx, cy, r, rot=math.pi/8):
    return [(cx + r*math.cos(rot + i*math.pi/4),
             cy + r*math.sin(rot + i*math.pi/4)) for i in range(8)]

img = Image.new('RGBA', (S, S), (0,0,0,0))
d = ImageDraw.Draw(img)

# 圆角方底（留少量透明边距，让图标在桌面有清晰轮廓）
m = int(S*0.045)
d.rounded_rectangle([m, m, S-m, S-m], radius=int(S*0.19), fill=BG)

# RA 八边红环
r_out = int(S*0.375)
r_in  = int(S*0.285)
d.polygon(octagon(C, C, r_out), fill=RED)
d.polygon(octagon(C, C, r_in),  fill=BG)
# 内圈暗红线
d.line(octagon(C, C, r_in), fill=RED_DK, width=int(S*0.016), joint='curve')
# 顶部高光弧（几条短线模拟RA像素感）
d.arc([C-r_out, C-r_out, C+r_out, C+r_out], start=195, end=250, fill=RED_HI, width=int(S*0.014))

# 中央「中」字
font_path = r"C:/Windows/Fonts/simhei.ttf"
font = ImageFont.truetype(font_path, int(S*0.36))
bbox = d.textbbox((0,0), "中", font=font)
tw, th = bbox[2]-bbox[0], bbox[3]-bbox[1]
x = C - tw/2 - bbox[0]
y = C - th/2 - bbox[1] + int(S*0.006)
d.text((x, y), "中", font=font, fill=WHITE)

# 输出多尺寸 ICO
sizes = [16, 24, 32, 48, 64, 128, 256]
img.save("launcher.ico", format='ICO', sizes=[(s,s) for s in sizes])

# 预览图（各尺寸拼版）
prev = Image.new('RGBA', (256*3, 256), (60,60,60,255))
ico = Image.open("launcher.ico")
for i,s in enumerate([256,128,64]):
    fr = ico.ico.getimage((s,s)).convert('RGBA')
    prev.paste(fr, (i*256, 0), fr)
prev.convert('RGB').save("launcher_icon_preview.png")
print("icon saved: launcher.ico", ico.ico.sizes())
