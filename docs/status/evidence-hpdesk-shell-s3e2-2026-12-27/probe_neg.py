import sys,time
sys.path.insert(0,'/tmp/s3e')
from qprobe import G
g=G('/tmp/s3e2/test/hepu-test-neg.img','/tmp/s3e2/run_neg',boot_wait=18.0,extra_net=['-nic','user,model=e1000'])
try:
    time.sleep(8)
    for l in g.tail(3000).splitlines():
        if 'NEG-WEATHER' in l or 'WEATHER]' in l or 'weatherd' in l: print(l)
finally: g.close()
