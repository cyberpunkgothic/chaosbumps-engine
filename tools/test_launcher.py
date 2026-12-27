#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE.
"""Click every control of the launcher with real window messages, without showing it, and check that each does
something: test_launcher.py GAMES OUTDIR  (GAMES = a Games folder with the original three games and optionally Small Soldiers; run from the project)"""
import subprocess,os,sys
R=os.getcwd()+'/'
if os.name!='nt': os.environ['LD_LIBRARY_PATH']=os.path.expanduser('~/xbuild/sdl3-linux/inst/lib')
if len(sys.argv)!=3: sys.exit(__doc__)
T=sys.argv[2].rstrip('/')+'/'; os.makedirs(T,exist_ok=True)
steps=[('about','click 100 30|click 100 70',1),('about ok','click 502 458',0),('manual','key 112',1),('esc','key 27',0),('options','click 570 480',1),('opt controls tab','click 210 135',1),('tick','click 150 170',1),('opt cancel','click 480 396',0),
('options','click 570 480',1),('opt ok','click 390 396',0),('remove','click 150 330',1),('remove cancel','click 435 320',0),('add','click 60 330',1),('folder radio','click 260 170',1),('wizard cancel','click 517 407',0),
('theme list','click 180 392',1),('standard','click 60 430',1),('theme list','click 180 392',1),('match','click 60 412',0),('play','click 570 440',1),('play ok','key 27',0),
('menu options','click 20 30|click 60 70',1),('esc','key 27',0),('menu add','click 20 30|click 60 117',1),('esc','key 27',0),('desktop icon','click 20 30|click 60 90',0),('menu, ticked','click 20 30',1),('esc','key 27',0),('icon away','click 20 30|click 60 90',0),('icon again','click 20 30|click 60 90',0),('view standard','click 60 30|click 80 70',1),('view match','click 60 30|click 80 52',0),
('f10 and back','key 121|key 27',0),('game 1','click 60 80',1),('game 3','click 60 200',0)]
if os.path.isfile(os.path.join(sys.argv[1], 'SmallSoldiers', 'imported.txt')):
    steps[-1:-1]=[('Small Soldiers','click 60 260',1),('Small Soldiers options','click 570 480',1),
                  ('close options','key 27',1)]
os.makedirs(T+'set_btn',exist_ok=True); open(T+'set_btn/launcher.ini','w').write('game=0\n')
L=['idle','click 60 200',f'shot {T}x0.bmp']
for i,(n,c,d) in enumerate(steps): L+=c.split('|')+['move 300 500',f'shot {T}x{i+1}.bmp']
open(T+'bx.txt','w').write('\n'.join(L+['click 628 12','wait 3000',f'shot {T}notclosed.bmp','quit'])+'\n')
if os.path.exists(T+'notclosed.bmp'): os.remove(T+'notclosed.bmp')
print('exit',subprocess.run([R+('build/ChaosBumpsEngine.exe' if os.name=='nt' else 'build/linux/ChaosBumpsEngine'),'--games',sys.argv[1],'--settings',T+'set_btn','--script',T+'bx.txt'],timeout=50).returncode)
f=lambda i:open(f'{T}x{i}.bmp','rb').read()
base=f(0); bad=0; prev=base
for i,(n,c,d) in enumerate(steps):
    v=f(i+1); ok=(v!=base and v!=prev) if d else v==base; bad+=not ok; prev=v
    if not ok: print('FAIL',i+1,n)
print(len(steps),'steps,',bad,'failed; X button', 'FAILED' if os.path.exists(T+'notclosed.bmp') else 'closes')
D=T+'set_btn/Desktop'; link='Escape from HorrorLand'+('.lnk' if os.name=='nt' else '.desktop'); got=os.listdir(D) if os.path.isdir(D) else []
print('desktop icon', 'made' if got==[link] else f'FAILED {got}')
if link in got: os.remove(D+'/'+link)
sys.exit(bad>0 or got!=[link])
