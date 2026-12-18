# sheet.py [every] [start] [count]: frames.bin from v3_pc (32x30 + 10 icon bytes per 0.25 s) -> sheet.png
import sys
from PIL import Image, ImageDraw
d=open('frames.bin','rb').read(); F=32*30+10; n=len(d)//F
ev=int(sys.argv[1]) if len(sys.argv)>1 else 4; st=int(sys.argv[2]) if len(sys.argv)>2 else 0; cnt=int(sys.argv[3]) if len(sys.argv)>3 else 48
idx=list(range(st,n,ev))[:cnt]; cols=12
sheet=Image.new('RGB',(cols*36,((len(idx)+cols-1)//cols)*46),(90,90,90)); dr=ImageDraw.Draw(sheet)
for j,i in enumerate(idx):
    f=d[i*F:(i+1)*F]; im=Image.new('RGB',(32,34),(200,210,180))
    for y in range(30):
        for x in range(32):
            if f[y*32+x]: im.putpixel((x,y+2),(30,40,30))
    for k in range(10):
        if f[960+k]:
            for dx in range(3): im.putpixel((1+(k%5)*6+dx, 0 if k<5 else 33),(200,0,0))
    x,y=(j%cols)*36,(j//cols)*46; sheet.paste(im,(x,y)); dr.text((x,y+34),"%.0f"%(i*0.25+0.25),fill=(255,255,0))
sheet.resize((sheet.width*3,sheet.height*3),Image.NEAREST).save('sheet.png'); print(n,'frames')
