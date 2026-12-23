import re,sys,base64,zlib,struct,collections
def png(d):
    p=8;idat=b''
    while p<len(d):
        n,ty=struct.unpack('>I4s',d[p:p+8]);c=d[p+8:p+8+n];p+=12+n
        if ty==b'IHDR':w,h,bd,ct=struct.unpack('>IIBB',c[:10])
        if ty==b'IDAT':idat+=c
    bpp={0:1,2:3,6:4,4:2}[ct]*bd//8;r=zlib.decompress(idat);st=w*bpp;prev=bytearray(st);rows=[]
    for y in range(h):
        f=r[y*(st+1)];l=bytearray(r[y*(st+1)+1:(y+1)*(st+1)])
        for i in range(st):
            a=l[i-bpp] if i>=bpp else 0;b=prev[i];c=prev[i-bpp] if i>=bpp else 0
            if f==1:x=a
            elif f==2:x=b
            elif f==3:x=(a+b)//2
            elif f==4:
                q=a+b-c;pa,pb,pc=abs(q-a),abs(q-b),abs(q-c);x=a if pa<=pb and pa<=pc else b if pb<=pc else c
            else:x=0
            l[i]=(l[i]+x)&255
        rows.append([tuple(l[i:i+bpp]) for i in range(0,st,bpp)]);prev=l
    return w,h,rows
t=open(sys.argv[1],errors='replace').read()
for m in re.finditer(r'<Text>([^<]{1,200})</Text>|<Image Name="([^"]+)"[^>]*>(.*?)</Image>',t,re.S):
    if m.group(1): print('T',m.group(1)); continue
    w,h,rows=png(base64.b64decode(re.sub(r'\s','',m.group(3))))
    c=collections.Counter(p for r in rows for p in r).most_common(6); print('IMG',m.group(2),w,h,c)
    k={v:i for i,(v,_) in enumerate(c)}
    for y in range(0,h,max(1,h//16)): print('   ',''.join(str(k.get(rows[y][x],'?')) for x in range(0,w,max(1,w//32))))
