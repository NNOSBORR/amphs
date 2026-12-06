"""Parser minimo do KV3 em texto que o Source2Viewer-CLI imprime com `-b PHYS`.

Suporta: objetos { k = v }, arrays [ a, b ], blobs binarios #[ hex ], strings "..",
numeros, true/false/null e flags tipo resource:"..". Blobs viram `bytes`.
"""
import re

_TOKEN = re.compile(
    r'#\[(?P<blob>[0-9A-Fa-f\s]*)\]'
    r'|"(?P<str>(?:[^"\\]|\\.)*)"'
    r'|(?P<punct>[{}\[\]=,])'
    r'|(?P<word>[^\s{}\[\]=,"]+)'
)


def _tokens(text):
    for m in _TOKEN.finditer(text):
        k = m.lastgroup
        if k == 'blob':
            yield ('blob', bytes.fromhex(''.join(m.group('blob').split())))
        elif k == 'str':
            yield ('str', m.group('str'))
        elif k == 'punct':
            yield ('p', m.group('punct'))
        else:
            yield ('w', m.group('word'))


def _scalar(w):
    if w == 'true':
        return True
    if w == 'false':
        return False
    if w == 'null':
        return None
    try:
        if re.fullmatch(r'-?\d+', w):
            return int(w)
        return float(w)
    except ValueError:
        return w


def parse(text):
    """Parseia o primeiro objeto KV3 de `text` (pula o cabecalho <!-- kv3 ... -->)."""
    start = text.index('{', text.index('-->') if '-->' in text else 0)
    toks = list(_tokens(text[start:]))
    pos = 0

    def value():
        nonlocal pos
        kind, v = toks[pos]
        pos += 1
        if kind == 'p' and v == '{':
            obj = {}
            while True:
                kind, v = toks[pos]
                if kind == 'p' and v == '}':
                    pos += 1
                    return obj
                if kind == 'p' and v == ',':
                    pos += 1
                    continue
                key = v
                pos += 1
                assert toks[pos] == ('p', '='), (key, toks[pos])
                pos += 1
                obj[key] = value()
        if kind == 'p' and v == '[':
            arr = []
            while True:
                kind, v = toks[pos]
                if kind == 'p' and v == ']':
                    pos += 1
                    return arr
                if kind == 'p' and v == ',':
                    pos += 1
                    continue
                arr.append(value())
        if kind == 'blob':
            return v
        if kind == 'str':
            return v
        return _scalar(v)

    return value()
