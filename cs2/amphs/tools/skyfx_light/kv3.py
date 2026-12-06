"""Small text KV3 reader/writer for our checked-in particle baselines."""
import json
import re

class Resource(str):
    pass

def loads(text):
    text = re.sub(r'<!--.*?-->', '', text, flags=re.S)
    tokens = re.findall(r'"(?:\\.|[^"\\])*"|[{}\[\]=,:]|[^\s{}\[\]=,:]+', text)
    index = 0
    def value():
        nonlocal index
        token = tokens[index]; index += 1
        if token == '{':
            result = {}
            while tokens[index] != '}':
                key = tokens[index]; index += 1
                assert tokens[index] == '='; index += 1
                result[key] = value()
                if tokens[index] == ',': index += 1
            index += 1
            return result
        if token == '[':
            result = []
            while tokens[index] != ']':
                result.append(value())
                if tokens[index] == ',': index += 1
            index += 1
            return result
        if token == 'resource':
            assert tokens[index] == ':'; index += 1
            return Resource(value())
        if token.startswith('"'): return json.loads(token)
        if token in ('true', 'false'): return token == 'true'
        return float(token) if any(c in token for c in '.eE') else int(token)
    result = value()
    assert index == len(tokens)
    return result

def dumps(value, depth=0):
    pad = '    ' * depth
    if isinstance(value, dict):
        return '{\n' + '\n'.join(pad + '    ' + k + ' = ' + dumps(v, depth+1) for k,v in value.items()) + '\n' + pad + '}'
    if isinstance(value, list):
        return '[ ' + ', '.join(dumps(v, depth) for v in value) + ' ]'
    if isinstance(value, Resource): return 'resource:' + json.dumps(str(value))
    return json.dumps(value)
