"""unit_texts.py: which blank lines count (those inside raw strings), and what a comparison names. No compiler."""
import contextlib
import io
import os
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import unit_texts  # noqa: E402

failed = 0


def check(what, ok, said=''):
    global failed
    failed += not ok
    print(f'{"ok  " if ok else "FAIL"} {what}' + ('' if ok else f': {said}'))


BLANK_LINES = [
    ('outside strings', 'int a;\n\n  \n\nint b;\n', 'int a;\nint b;\n'),
    ('inside a raw string', 'x = R"(one\n\n \ntwo)";\n\ny;\n', 'x = R"(one\n\n \ntwo)";\ny;\n'),
    ('with a delimiter and a false end', 'x = LR"hlsl(a)"\n\nb)hlsl";\n\ny;\n', 'x = LR"hlsl(a)"\n\nb)hlsl";\ny;\n'),
    ('a second raw string on the line that ends the first', 'f(R"(a\n\n)", R"(b\n\n)");\n\n', 'f(R"(a\n\n)", R"(b\n\n)");\n'),
    ('a start inside a plain string', 'x = "R\\"(";  y = "R"; z("aR\\"(");\n\nb;\n', 'x = "R\\"(";  y = "R"; z("aR\\"(");\nb;\n'),
    ("a quote as a character, a number with '", 'c = \'"\'; n = 1\'000; s = R"(\n\n)";\n\n', 'c = \'"\'; n = 1\'000; s = R"(\n\n)";\n'),
    ('a name that ends in R', 'BAR"(";\n\nb;\n', 'BAR"(";\nb;\n'),
]
for what, before, after in BLANK_LINES:
    got = b''.join(unit_texts.without_blank_lines(io.BytesIO(before.encode()))).decode()
    check('blank lines ' + what, got == after, repr(got))


def verdict(a, b):
    """a, b: {unit: text}, with 'build' for build.txt."""
    with tempfile.TemporaryDirectory() as d:
        for side, units in (('a', a), ('b', b)):
            os.makedirs(os.path.join(d, side, 'texts'))
            for name, text in units.items():
                path = 'build.txt' if name == 'build' else f'texts/{name}.txt'
                with open(os.path.join(d, side, path), 'w', encoding='utf-8') as f:
                    f.write(text)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = unit_texts.main(['', 'compare', os.path.join(d, 'a'), os.path.join(d, 'b')])
        return code, out.getvalue()


BASE = {'P main.cpp': 'a\nb\n', 'L loader.cpp': 'c\n', 'build': 'cl a\nlink b\n'}
for what, change, want, words in [
    ('the same', {}, 0, 'same text    P main.cpp  (2 lines)'),
    ('another line', {'P main.cpp': 'a\nB\n'}, 1, 'OTHER TEXT   P main.cpp, first in line 2'),
    ('a line more', {'P main.cpp': 'a\nb\nc\n'}, 1, 'was: (the end)'),
    ('a unit more', {'Q new.cpp': 'x\n'}, 1, 'OTHER UNITS  Q new.cpp is new'),
    ('another command', {'build': 'cl a\nlink /out:b /X\n'}, 1, 'OTHER BUILD  /out:b\n  was: b\n  is : /out:b /X\n'),
    ('a command more', {'build': 'cl a\nlink b\nrc c\n'}, 1, 'OTHER BUILD  is new: rc c'),
    ('the commands in another order', {'build': 'link b\ncl a\n'}, 1, 'another order'),
]:
    code, said = verdict(BASE, {**BASE, **change})
    check('compare: ' + what, code == want and words in said, f'exit {code}\n{said}')
sys.exit(1 if failed else 0)
