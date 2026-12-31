import re, ctypes, pathlib, sys
ws = pathlib.Path(__file__).resolve().parents[1]
lib = ctypes.CDLL(str(ws / 'third_party/bin/mupdfcpp64.dll'))
names = set()
for p in (ws / 'src').glob('*'):
    if p.suffix in ('.cpp', '.h', '.inc'):
        names.update(re.findall(r'\b(?:fz|pdf)_\w+', p.read_text('utf-8')))
names.update('fz_new_context_imp fz_push_try fz_do_try fz_do_catch fz_do_always fz_var_imp fz_var fz_identity fz_infinite_rect'.split())
have = [n for n in sorted(names) if hasattr(lib, n)]
missing = [n for n in sorted(names) if not hasattr(lib, n) and n.startswith(('fz_', 'pdf_'))]
print('exports', len(have))
print('missing (may be types/local):', [m for m in missing if not m.startswith(('pdf_line', 'pdf_keyword', 'pdf_norm', 'pdf_normal', 'pdf_pick', 'pdf_select', 'pdf_utf'))])
pathlib.Path(sys.argv[1]).write_text('LIBRARY mupdfcpp64.dll\nEXPORTS\n' + '\n'.join(n + (' DATA' if n in ('fz_identity', 'fz_infinite_rect') else '') for n in have) + '\n')
