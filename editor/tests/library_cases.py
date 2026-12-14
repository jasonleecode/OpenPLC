"""Exercise every library entry through a native FBD, including C linkage."""
from pathlib import Path
import xml.etree.ElementTree as ET


def library_cases(inp, block, out):
    entries = ET.parse(Path(__file__).resolve().parents[1] / 'src/conf/library.xml')
    for entry in entries.iter():
        if entry.tag not in ('function', 'functionBlock'):
            continue
        name = entry.get('name')
        mapping = {'ANY': 'INT', 'ANY_BIT': 'WORD', 'ANY_REAL': 'REAL',
                   'ANY_INT': 'INT', 'ANY_NUM': 'REAL' if name == 'EXPT' else 'INT'}
        inputs = entry.findall('input')
        outputs = entry.findall('output')
        instance = name + '_0' if entry.tag == 'functionBlock' else ''
        args = [(p.get('name'), i, '') for i, p in enumerate(inputs, 1)]
        pins = [p.get('name') for p in outputs]
        graph = ''.join(inp(i, 'Var' + str(i)) for _, i, _ in args)
        graph += block(50, name, args, pins + (['ENO'] if instance else []), instance=instance)
        graph += ''.join(out(100+i, 'Result'+str(i), 50, pin) for i, pin in enumerate(pins))
        variables = []
        for prefix, ports, start in [('Var', inputs, 1), ('Result', outputs, 0)]:
            for i, p in enumerate(ports, start):
                variables.append((prefix+str(i), mapping.get(p.get('type'), p.get('type')), ''))
        if instance:
            variables.append((instance, name, ''))
        # No scan for arbitrary default inputs, e.g. DIV with zero divisor.
        yield name.replace('*', 'any'), graph, variables, None, ''
        if entry.get('extensible') == 'yes':
            extra = 'IN' + str(int(inputs[-1].get('name')[2:])+1)
            args.append((extra, 40, ''))
            extended = graph[:graph.index('<block')] + inp(40, 'Var1' if name != 'MUX' else 'Var2')
            extended += block(50, name, args) + out(100, 'Result0', 50)
            yield 'extended_'+name, extended, variables, None, ''

    def scan(name, values, result, check):
        entry = entries.find(f'.//*[@name="{name}"]')
        args = [(p.get('name'), i, '') for i, p in enumerate(entry.findall('input'), 1)]
        graph = ''.join(inp(i, 'Arg'+str(i)) for _, i, _ in args)
        graph += block(50, name, args) + out(51, 'Answer', 50)
        variables = [('Arg'+str(i), t, v) for i, (t, v) in enumerate(values, 1)]
        variables.append(('Answer', result, ''))
        return 'scan_'+name.replace('*', 'any')+'_'+values[0][0], graph, variables, 'CHECK('+check+');', ''

    for t in ['REAL', 'LREAL']:
        yield scan('ATAN2', [(t, '1.0'), (t, '-1.0')], t, 'fabs(V(ANSWER)-2.35619449)<0.00001')
        yield scan('TRUNC', [(t, '-2.9')], 'INT' if t == 'REAL' else 'DINT', 'V(ANSWER)==-2')
    for t in ['BYTE', 'WORD', 'DWORD', 'LWORD']:
        yield scan('XOR', [(t, '12'), (t, '10')], t, 'V(ANSWER)==6')
    yield scan('XOR', [('BOOL', 'TRUE'), ('BOOL', 'TRUE')], 'BOOL', '!V(ANSWER)')
    yield scan('*_TO_BOOL', [('BOOL', 'TRUE')], 'BOOL', 'V(ANSWER)')
    yield scan('*_TO_INT', [('REAL', '7.6')], 'INT', 'V(ANSWER)==8')
    yield scan('*_TO_STRING', [('INT', '7')], 'STRING', "V(ANSWER).len==1 && V(ANSWER).body[0]=='7'")
    yield scan('SUB_DATE', [('DATE', 'D#2024-03-01'), ('DATE', 'D#2024-02-28')], 'TIME', 'V(ANSWER).tv_sec==172800')
    yield scan('SUB_TOD', [('TOD', 'TOD#03:00:00'), ('TOD', 'TOD#03:00:01')], 'TIME', 'V(ANSWER).tv_sec==-1')
    yield scan('SUB_DT', [('DT', 'DT#2024-01-02-00:00:01'), ('DT', 'DT#2024-01-01-23:59:59')], 'TIME', 'V(ANSWER).tv_sec==2')
    yield scan('ADD_DATE_TIME', [('DATE', 'D#1970-01-02'), ('TIME', 'T#1h')], 'DT', 'V(ANSWER).tv_sec==90000')

    graph = inp(1, 'X') + inp(2, 'Counter')
    graph += block(3, 'UpdateCount', [('N', 1, '')], ['OUT', 'Twice']).replace(
        '</block>', '<inOutVariables><variable formalParameter="State"><connectionPointIn>'
        '<connection refLocalId="2"/></connectionPointIn><connectionPointOut/>'
        '</variable></inOutVariables></block>')
    graph += out(4, 'SumValue', 3) + out(5, 'DoubleValue', 3, 'Twice') + out(6, 'NewState', 3, 'State')
    variables = [('X', 'INT', '4'), ('Counter', 'INT', '2'), ('SumValue', 'INT', ''),
                 ('DoubleValue', 'INT', ''), ('NewState', 'INT', '')]
    yield 'library_function_io', graph, variables, (
        'CHECK(V(COUNTER)==3 && V(NEWSTATE)==3 && V(SUMVALUE)==7 && V(DOUBLEVALUE)==8);'), ''

    graph = inp(1, 'LoadTime') + inp(2, 'Preset')
    graph += block(3, 'RTC', [('IN', 1, ''), ('PDT', 2, '')], ['ENO','Q','CDT'], instance='ClockFB')
    graph += out(4, 'Active', 3, 'Q') + out(5, 'NowValue', 3, 'CDT')
    variables = [('LoadTime','BOOL','TRUE'), ('Preset','DT','DT#1970-01-02-00:00:00'),
                 ('Active','BOOL',''), ('NowValue','DT',''), ('ClockFB','RTC','')]
    yield 'scan_rtc', graph, variables, 'CHECK(V(ACTIVE) && V(NOWVALUE).tv_sec==86400);', ''
