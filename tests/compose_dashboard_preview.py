"""Compose actual LVGL captures at integer scale; requires Pillow."""
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont
ROOT = Path(__file__).resolve().parents[1]
SHOTS = ROOT / 'docs/screenshots'
FONT = ROOT / 'assets/fonts/NotoSansCJKsc-Regular.otf'
font = ImageFont.truetype(str(FONT), 19)
small = ImageFont.truetype(str(FONT), 14)
labels = ['仪表 · 三色进度环', '网络 · 连接与密码', '模式 · USB / WiFi', '显示 · 图标设置', 'SMB · 独立共享面板', '存储 · 卡片操作', '系统 · 设备维护', '关于 · PWM 诊断']

def compose(dark):
    canvas = Image.new('RGB', (1040, 1260), '#0a1220' if dark else '#eaf0f8')
    draw = ImageDraw.Draw(canvas)
    fg = '#ecf4ff' if dark else '#203b58'
    draw.text((24, 15), '无线U盘  /  卡片界面', font=font, fill=fg)
    draw.text((24, 46), '实际 LVGL 渲染 · 160 × 80 · 模拟状态数据 · 3 倍像素展示', font=small, fill='#8ba0ba' if dark else '#61768b')
    for page in range(8):
        x = 24 + page % 2 * 512; y = 84 + page // 2 * 290
        draw.text((x, y), labels[page], font=font, fill=fg)
        draw.rounded_rectangle((x-4, y+31, x+484, y+279), radius=14, fill='#25344a' if dark else '#c8d6e7')
        focus = 1 if page == 3 else 0 if page in (5, 6) else -1
        im = Image.open(SHOTS / f'dashboard/new-0-{dark}-{page}-{focus}.ppm')
        canvas.paste(im.resize((480, 240), Image.Resampling.NEAREST), (x, y+35))
    canvas.save(SHOTS / ('dashboard-current.png' if dark else 'dashboard-light-current.png'))

for dark in (0,1): compose(dark)
canvas=Image.new('RGB',(1040,640),'#0a1220');draw=ImageDraw.Draw(canvas)
for i,(filename,name) in enumerate([
 ('new-0-1-3-4.ppm','镜像与色序'),('new-0-1-3-7.ppm','反色与校准'),
 ('confirm-0-1-6-1.ppm','重启确认'),('new-0-0-3-1.ppm','浅色主题')]):
 x=24+i%2*512;y=15+i//2*310
 draw.text((x,y),name,font=font,fill='#ecf4ff')
 im=Image.open(SHOTS/'dashboard'/filename)
 canvas.paste(im.resize((480,240),Image.Resampling.NEAREST),(x,y+35))
canvas.save(SHOTS/'dashboard-settings-current.png')
canvas=Image.new('RGB',(1040,550),'#0a1220');draw=ImageDraw.Draw(canvas)
for i,page in enumerate((0,3,4,7)):
 x=24+i*256
 draw.text((x,12),labels[page].split(' · ')[0]+' / 竖屏',font=font,fill='#ecf4ff')
 im=Image.open(SHOTS/f'dashboard/new-1-1-{page}-{1 if page==3 else -1}.ppm')
 canvas.paste(im.resize((240,480),Image.Resampling.NEAREST),(x,50))
canvas.save(SHOTS/'dashboard-portrait-current.png')
print('Saved actual LVGL previews: dark/light/settings/portrait')
