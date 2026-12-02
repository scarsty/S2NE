import os
import ida_auto
import ida_hexrays
import ida_funcs
import ida_lines
import ida_nalt
import ida_pro
import idautils
import idc

ida_auto.auto_wait()
out = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'analysis')
os.makedirs(out, exist_ok=True)
selected = set()
with open(os.path.join(out, 'resource-xrefs.txt'), 'w', encoding='utf-8') as f:
    for s in idautils.Strings():
        text = str(s)
        if any(k in text.lower() for k in ['.cel', '.pal', '.prg', '.pcx', '.bin', 'title', 'logo', 'opening', 'intro']):
            f.write('%08X %s\n' % (s.ea, text))
            for x in idautils.XrefsTo(s.ea):
                fn = ida_funcs.get_func(x.frm)
                f.write('  %08X %s\n' % (x.frm, idc.get_func_name(x.frm)))
                if fn:
                    selected.add(fn.start_ea)
    for ea in idautils.Functions():
        if any(k in idc.get_func_name(ea).lower() for k in ['winmain', 'start']):
            selected.add(ea)
with open(os.path.join(out, 'opening-functions.txt'), 'w', encoding='utf-8') as f:
    available = ida_hexrays.init_hexrays_plugin()
    f.write('Hex-Rays available: %s\n' % available)
    for ea in sorted(selected):
        f.write('\nFUNCTION %08X %s\n' % (ea, idc.get_func_name(ea)))
        if available:
            try:
                f.write(str(ida_hexrays.decompile(ea)) + '\n')
                continue
            except Exception as ex:
                f.write('Decompilation failed: %s\n' % ex)
        for ins in idautils.FuncItems(ea):
            f.write('%08X %s\n' % (ins, ida_lines.tag_remove(idc.generate_disasm_line(ins, 0))))
ida_pro.qexit(0)
