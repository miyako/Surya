# Original sample documents for the site; nothing here comes from a third party.
import sys
from PIL import Image,ImageDraw,ImageFont
J='/System/Library/Fonts/ヒラギノ角ゴシック W%d.ttc'; H='/System/Library/Fonts/Helvetica.ttc'; T='/System/Library/Fonts/Supplemental/Times New Roman.ttf'; TB='/System/Library/Fonts/Supplemental/Times New Roman Bold.ttf'
f=ImageFont.truetype
out=sys.argv[1]
im=Image.new('RGB',(1240,1500),'#fdfcf8'); g=ImageDraw.Draw(im); K='#1b1b1b'
g.text((620,110),'御 請 求 書',font=f(J%6,54),fill=K,anchor='mm')
g.text((90,210),'株式会社サンプル商事 御中',font=f(J%6,32),fill=K); g.line((90,258,560,258),fill=K,width=2)
g.text((90,285),'下記のとおりご請求申し上げます。',font=f(J%3,24),fill=K)
for i,t in enumerate(['請求番号: INV-2026-1042','発行日: 2026年12月1日','お支払期限: 2026年12月31日']): g.text((790,210+i*40),t,font=f(J%3,24),fill=K)
g.text((90,370),'ご請求金額',font=f(J%3,28),fill=K); g.text((330,360),'¥172,700(税込)',font=f(J%6,40),fill=K); g.line((90,420,760,420),fill=K,width=3)
X=[90,610,760,950,1150]; rows=[('品目','数量','単価','金額'),('文書スキャン作業','1,000','¥120','¥120,000'),('データ入力','25','¥1,200','¥30,000'),('納品用メディア','2','¥3,500','¥7,000'),('小計','','','¥157,000'),('消費税(10%)','','','¥15,700'),('合計','','','¥172,700')]
y=480
for r,row in enumerate(rows):
    h=58; span=r>=4
    if r==0: g.rectangle((X[0],y,X[-1],y+h),fill='#e8ecf4')
    if span:
        g.rectangle((X[0],y,X[3],y+h),outline=K,width=2); g.rectangle((X[3],y,X[4],y+h),outline=K,width=2)
        g.text((X[3]-16,y+h/2),row[0],font=f(J%6,24),fill=K,anchor='rm'); g.text((X[4]-16,y+h/2),row[3],font=f(J%6,24),fill=K,anchor='rm')
    else:
        for c in range(4):
            g.rectangle((X[c],y,X[c+1],y+h),outline=K,width=2)
            if r==0: g.text(((X[c]+X[c+1])/2,y+h/2),row[c],font=f(J%6,24),fill=K,anchor='mm')
            elif c==0: g.text((X[0]+16,y+h/2),row[c],font=f(J%3,24),fill=K,anchor='lm')
            else: g.text((X[c+1]-16,y+h/2),row[c],font=f(J%3,24),fill=K,anchor='rm')
    y+=h
g.text((90,960),'お振込先',font=f(J%6,30),fill=K)
for i,t in enumerate(['・サンプル銀行 本店営業部 普通 1234567','・口座名義: カ)サンプルシステム','・振込手数料は貴社にてご負担ください。']): g.text((110,1015+i*42),t,font=f(J%3,24),fill=K)
g.text((90,1190),'備考',font=f(J%6,30),fill=K); g.text((90,1240),'本書に関するお問い合わせは、経理部までご連絡ください。',font=f(J%3,24),fill=K)
g.text((620,1430),'1 / 1',font=f(J%3,22),fill=K,anchor='mm'); im.save(out+'/invoice.png')
im=Image.new('RGB',(1240,1500),'white'); g=ImageDraw.Draw(im)
g.text((620,60),'Notes on Document Imaging',font=f(T,24),fill=K,anchor='mm')
g.text((90,120),'2. Resolution and Accuracy',font=f(TB,44),fill=K)
def para(y,t,w=78):
    import textwrap
    for l in textwrap.wrap(t,w): g.text((90,y),l,font=f(T,30),fill=K); y+=42
    return y
y=para(200,'Recognition quality depends on how many pixels each character receives. A page of width w inches scanned at d dots per inch has w × d pixels, and a character of height h points covers')
g.text((620,y+45),'p  =  h d / 72',font=f('/System/Library/Fonts/Supplemental/Times New Roman Italic.ttf',38),fill=K,anchor='mm'); g.text((1130,y+45),'(1)',font=f(T,30),fill=K,anchor='mm')
y=para(y+100,'pixels. Table 1 lists the values for ten point text. Below about sixteen pixels, small marks such as accents and decimal points start to disappear.')
g.text((620,y+45),'Table 1: Character height for 10 pt text',font=f(T,28),fill=K,anchor='mm'); y+=80
X=[270,520,740,970]
for r,row in enumerate([('Scan mode','dpi','Pixels'),('Fax','100','13.9'),('Office','192','26.7'),('Archive','300','41.7')]):
    for c in range(3): g.rectangle((X[c],y,X[c+1],y+54),outline=K,width=2); g.text(((X[c]+X[c+1])/2,y+27),row[c],font=f(TB if r==0 else T,28),fill=K,anchor='mm')
    y+=54
g.text((90,y+50),'2.1 Practical advice',font=f(TB,34),fill=K); y+=110
for t in ('Scan at 192 dpi or more.','Keep the original page size.','Prefer lossless images over JPEG.'): g.text((120,y),'•  '+t,font=f(T,30),fill=K); y+=46
g.text((620,1430),'7',font=f(T,26),fill=K,anchor='mm'); im.save(out+'/article.png')
