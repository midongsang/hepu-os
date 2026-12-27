import sys, time, subprocess
sys.path.insert(0,'/home/user/Doubao/chats/38452875115179010/hepu-os/tools')
import gui_test as gt
D='/tmp/s3e4_final/ev100'
def ser():
    return open(D+'/serial.log','rb').read().decode('utf-8','ignore')
def qev(ev):
    q=gt.Qmp(D+'/qmp.sock'); q.cmd('input-send-event',events=[ev]); q.close()
def click(x,y):
    q=gt.Qmp(D+'/qmp.sock')
    for ev in [
        {'type':'abs','data':{'axis':'x','value':x*32}},
        {'type':'abs','data':{'axis':'y','value':y*32768//768}},
        {'type':'abs','data':{'axis':'y','value':y*32768//768}},
        {'type':'btn','data':{'down':True,'button':'left'}},
        {'type':'btn','data':{'down':False,'button':'left'}},
    ]:
        q.cmd('input-send-event',events=[ev]); time.sleep(0.18)
    q.close(); time.sleep(0.6)
def shot(name):
    h=gt.Hmp(D+'/mon.sock'); h.cmd('screendump '+D+'/'+name+'.ppm'); time.sleep(0.4); h.close()
    from PIL import Image
    im=Image.open(D+'/'+name+'.ppm').convert('RGB'); im.save(D+'/'+name+'.png'); return im

s0=ser()
ready0=s0.count('[SETTINGS-GUI] READY')
# open sidebar -> Settings
click(22,60); time.sleep(1)
click(55,245); time.sleep(3)
s1=ser()
assert s1.count('[SETTINGS-GUI] READY')==ready0+1, 'Settings did not launch: '+str(s1.count('[SETTINGS-GUI] READY'))
pg0=s1.count('page=4 name=DISPLAY')
click(70,363); time.sleep(2)
assert ser().count('page=4 name=DISPLAY')==pg0+1, 'Display page not opened'
im_on=shot('06-display-shadow-on-100')
ss0=ser().count('display set-shadow')
click(675,345); time.sleep(2)
s2=ser()
print('shadow=0 log present:', 'set-shadow shadow=0' in s2, s2.splitlines()[-5:])
im_off=shot('07-display-shadow-off-100')
click(753,345); time.sleep(2)
s3=ser()
print('shadow=1 restored count:', s3.count('set-shadow shadow=1'))
im_res=shot('08-display-shadow-restored-100')
for nm,im in [('on',im_on),('off',im_off),('res',im_res)]:
    # find bottom edge of Settings window: last row along x=450 with window cream >230
    print(nm, [ (y, im.getpixel((450,y))) for y in (650,654,658,664,670) ])
# restore classic cursor if modern active: click CLASSIC then close via Esc key (safer than X coord)
h=gt.Hmp(D+'/mon.sock'); h.cmd('sendkey esc'); h.close(); time.sleep(2)
click(300,300); time.sleep(1)
shot('09-desktop-clean-glass-final-100')
print('EXIT count now:', ser().count('[SETTINGS-GUI] EXIT'))
