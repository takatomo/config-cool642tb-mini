#!/usr/bin/env python3
"""Execute BobTail's combo and ZMK's tap dance together, in the right ELF's order."""
import argparse, re, struct, subprocess, tempfile
from pathlib import Path
from elftools.elf.elffile import ELFFile

here=Path(__file__).resolve().parent
src=here.parents[1]/"src"
def fixture(build):
    d=build/'zephyr'
    with (d/'zmk.elf').open('rb') as f:
        elf=ELFFile(f)
        table=elf.get_section_by_name('.symtab')
        def sym(n):
            values=table.get_symbol_by_name(n)
            assert values and len(values)==1,n
            return values[0]
        subs=['behavior_hold_tap','nakano_combo','behavior_tap_dance','keymap']
        order={n:sym(f'zmk_event_sub_{n}zmk_position_state_changed')['st_value'] for n in subs}
        names=sorted(order,key=order.get)
        print('Linked listeners:', ' > '.join(f'{n} @ {order[n]:#x}' for n in names),flush=True)
        assert names[0]==subs[0] and names[-1]==subs[-1]
        item=sym('dt_defaults')
        sect=elf.get_section(item['st_shndx'])
        off=item['st_value']-sect['sh_addr']
        data=sect.data()[off:off+item['st_size']]
    combos=[]
    for u,n,keys,sr,reserved,t,idle,m,b,p1,p2 in struct.iter_unpack('<BB4sBBHhI20sII',data):
        assert reserved == 0
        name=b.split(b'\0',1)[0].decode('ascii')
        assert re.fullmatch(r'\w+',name)
        combos.append('{%d,%d,{%s},%d,0,%d,%d,%d,"%s",%du,%du}'%(
            u,n,','.join(str(x) for x in keys[:n]),sr,t,idle,m,name,p1,p2))
    assert len(combos)==18 and combos[0]=='{1,2,{18,19},0,0,50,-1,3,"lang_jk_tap",0u,0u}'
    dts=(d/'zephyr.dts').read_text()
    node=re.search(r'lang_jk_tap: lang_jk_tap \{(.*?)\};',dts,re.S)[1]
    term=int(re.search(r'tapping-term-ms = < (\w+) >',node)[1],0)
    usages=[int(v,0) for v in re.findall(r'&kp (\w+)',node)]
    assert term==200 and usages==[0x70091,0x70090]
    maxheld=int(re.search(r'CONFIG_ZMK_BEHAVIOR_TAP_DANCE_MAX_HELD=(\d+)',(d/'.config').read_text())[1])
    return names==subs, (f'#define COMBO_FIRST {int(names==subs)}\n#define TERM {term}\n'
                         f'#define ENGLISH {usages[0]}\n#define KANA {usages[1]}\n'
                         f'#define CONFIG_ZMK_BEHAVIOR_TAP_DANCE_MAX_HELD {maxheld}\n'), ',\n'.join(combos)

def run(build,zmk,broken):
    correct,defs,defaults=fixture(build)
    combo=(src/'combo_rt.c').read_text()
    a=combo.index('#define MAX_PRESSED_COMBOS')
    b=combo.index('#define DT_DRV_COMPAT nakano_combos')
    c=combo.index('static void set_defaults')
    td=(zmk/'app/src/behaviors/behavior_tap_dance.c').read_text()
    d=td.index('#define ZMK_BHV_TAP_DANCE_MAX_HELD')
    e=td.index('static const struct behavior_driver_api behavior_tap_dance_driver_api')
    f=td.index('static int tap_dance_position_state_changed_listener',e)
    g=td.index('#define _TRANSFORM_ENTRY',f)
    code=(defs+'#include "host.h"\n'+combo[a:b]+'static const struct nakano_combo dt_defaults[] = {\n'
          +defaults+'\n};\n'+combo[c:]+'\n'+td[d:e]+td[f:g]+'\n#include "cases.c"\n')
    with tempfile.TemporaryDirectory() as folder:
        p=Path(folder)/'check.c'
        p.write_text(code)
        exe=p.with_suffix('')
        subprocess.run(['cc','-std=c11','-I',str(here),'-I',str(src),'-O1','-g',
                        '-fsanitize=address,undefined','-fno-sanitize-recover=all',
                        '-o',str(exe),str(p)],check=True)
        subprocess.run([str(exe)],check=True)
    if correct==broken:
        raise RuntimeError('Unexpected combo/tap-dance order')
    print('Known failure reproduced' if broken else 'PASS: single = LANG2, double = LANG1')

if __name__=='__main__':
    if not __debug__:raise SystemExit('Run without -O')
    cli=argparse.ArgumentParser()
    cli.add_argument('right_build',type=Path)
    cli.add_argument('zmk',type=Path)
    cli.add_argument('--expect-broken',action='store_true',help='Only for the archived affected build')
    args=cli.parse_args()
    run(args.right_build,args.zmk,args.expect_broken)
