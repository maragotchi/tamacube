# mod_file_test.py GAME.bin ...: makes mods for each game with tools/mod_tool.py and puts them through the firmware's own reader (app/mod_file.h).
# Needs the ziglang package (a C++ compiler). The games are only read.
import subprocess,sys,os,random,glob,struct
HERE=os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0,os.path.join(HERE,"..","..")); sys.dont_write_bytecode=True
import mod_tool as T, io
import tempfile; D=tempfile.mkdtemp(prefix="modtest").replace("\\","/"); os.makedirs(D,exist_ok=True); PY=sys.executable
subprocess.run([PY,"-m","ziglang","c++","-O1","-fsanitize=undefined","-fno-sanitize-recover=all","-std=c++17","-o",D+"/t.exe",os.path.join(HERE,"mod_file_test.cpp")],check=True)
tool=lambda *a: subprocess.run([PY,os.path.join(HERE,"..","..","mod_tool.py"),*a],capture_output=True,text=True)
games=sys.argv[1:]; fail=0
def case(path):
    out=[]; n=os.path.basename(path)[:-4].replace(" ","_").replace("'",""); old=open(path,"rb").read()
    old,dev,title,code=T.read_game(path); lo,hi=T.SAVES[dev]; R=random.Random(n)
    a=bytearray(old)
    spots=[code+0x40, code+0x44, (code&~0xffff)+0xfff8]           # code, and up to a piece's end
    blank=[p for p in range(len(old)//65536) if old[p*65536:(p+1)*65536].count(0xff)==65536 and not(p*65536<hi and (p+1)*65536>lo)]
    spots+=[x for x in (R.randrange(0x20000,0x3c0000) for _ in range(200)) if x//65536 not in blank][:20]
    for s in spots:
        for i in range(R.choice([1,2,8,300])):
            if s+i<len(a) and not lo<=s+i<hi: a[s+i]=(a[s+i]+1+i%200)&255
    for p in blank[:2]: a[p*65536+0x100:p*65536+0x400]=bytes(R.randrange(256) for _ in range(0x300))
    o=f"{D}/{n}_o.bin"; c=f"{D}/{n}_c.bin"; m=f"{D}/{n}.tmod"; open(o,"wb").write(old); open(c,"wb").write(a)
    r=tool("make",o,c,"-o",m,"--name","Test "+n[:20],"--author","Tester","--about","A test"); out.append(r.stdout.strip()+r.stderr.strip())
    r2=subprocess.run([os.path.abspath(D+"/t.exe"),o,c,dev,m],capture_output=True,text=True); out.append(r2.stdout+r2.stderr[-400:])
    # a second mod elsewhere, and one that clashes
    b=bytearray(old); s=0x3a0000
    s=next(x for x in list(range(0x3a0000,0x3c0000,256))+list(range(0x20000,0x3a0000,256)) if old[x]!=0xff and a[x-256:x+512]==old[x-256:x+512])
    b[s]=(b[s]+1)&255; c2=f"{D}/{n}_c2.bin"; m2=f"{D}/{n}_2.tmod"; open(c2,"wb").write(b); tool("make",o,c2,"-o",m2,"--name","Second","--author","T")
    r3=subprocess.run([os.path.abspath(D+"/t.exe"),o,"-",dev,m,m2],capture_output=True,text=True); two=r3.stdout.count(": fit 0,")==2 and r3.returncode==0; out.append("two mods together: "+("ok" if two else "FAIL "+r3.stdout))
    r4=subprocess.run([os.path.abspath(D+"/t.exe"),o,"-",dev,m,m],capture_output=True,text=True); cl=r4.stdout.count(": fit 0,")==1; out.append("the same change twice is refused: "+("ok" if cl else "FAIL"+r4.stdout))
    r5=subprocess.run([os.path.abspath(D+"/t.exe"),"fuzz",o,dev,m,"3000"],capture_output=True,text=True); out.append(r5.stdout+r5.stderr[-300:])
    big=True
    if len(blank)>=5:
        b=bytearray(old)
        for q in blank[:5]: b[q*65536+5]=0
        open(c2,"wb").write(b); tool("make",o,c2,"-o",m2,"--name","Big","--author","T"); r7=subprocess.run([os.path.abspath(D+"/t.exe"),o,"-",dev,m2],capture_output=True,text=True); big="FAIL applied" in r7.stdout and "5 new pieces" in r7.stdout
        out.append("five empty areas (over the limit) refused: "+("ok" if big else "FAIL "+r7.stdout))
    s=bytearray(old); s[lo+0x10]^=1; open(c2,"wb").write(s); r6=tool("make",o,c2,"-o",m2+"x","--name","x","--author","x"); sv="keeps its saves" in r6.stderr; out.append("save area refused by the tool: "+("ok" if sv else "FAIL"))
    good="ALL OK" in r2.stdout and two and cl and r5.returncode==0 and sv and big
    for f in (o,c,c2): os.remove(f)
    return title,good,"\n".join(out)
from concurrent.futures import ThreadPoolExecutor
with ThreadPoolExecutor(4) as ex:
    for (t,g,o),p in zip(ex.map(case,games),games): print("==",t,"PASS" if g else "FAIL"); fail+=not g; print(o if not g or "-v" in os.environ.get("V","") else o.splitlines()[0]+" | "+[l for l in o.splitlines() if l.startswith("fuzz")][0])
print("FAILED" if fail else "ALL GAMES PASS",len(games))
