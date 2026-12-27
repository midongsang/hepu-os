import sys,time
sys.path.insert(0,'/home/user/Doubao/chats/38452875115179010/hepu-os/tools')
import gui_test as gt
import os; base=os.environ.get('RUNBASE','/tmp/s3e3/run')
cmd=sys.argv[1]
if cmd=='shot':
    h=gt.Hmp(base+'/mon.sock'); time.sleep(.2)
    ppm=base+'/'+sys.argv[2]+'.ppm'
    h.cmd('screendump '+ppm); time.sleep(.5)
    from PIL import Image
    Image.open(ppm).save(base+'/'+sys.argv[2]+'.png'); h.close()
elif cmd in ('move','click'):
    q=gt.Qmp(base+'/qmp.sock')
    x,y=int(sys.argv[2]),int(sys.argv[3])
    q.cmd('input-send-event',events=[{'type':'abs','data':{'axis':'x','value':x*32}}]); time.sleep(.25)
    q.cmd('input-send-event',events=[{'type':'abs','data':{'axis':'y','value':y*32768//768}}]); time.sleep(.25)
    q.cmd('input-send-event',events=[{'type':'abs','data':{'axis':'y','value':y*32768//768}}]); time.sleep(.3)
    if cmd=='click':
        q.cmd('input-send-event',events=[{'type':'btn','data':{'down':True,'button':'left'}}]); time.sleep(.15)
        q.cmd('input-send-event',events=[{'type':'btn','data':{'down':False,'button':'left'}}]); time.sleep(.4)
    q.close()
elif cmd=='key':
    h=gt.Hmp(base+'/mon.sock'); h.cmd('sendkey '+sys.argv[2]); h.close()
