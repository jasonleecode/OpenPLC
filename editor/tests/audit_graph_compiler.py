#!/usr/bin/env python3
"""Compile graph cases and execute C assertions (also registered with CTest)."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET


def inp(lid, expr):
    return f'<inVariable localId="{lid}"><expression>{expr}</expression><connectionPointOut/></inVariable>'


def block(lid, typ, args, outputs=('OUT',), order=0, instance=''):
    ports = ''.join(f'<variable formalParameter="{port}"><connectionPointIn><connection refLocalId="{src}" formalParameter="{param}"/></connectionPointIn></variable>' for port, src, param in args)
    outs = ''.join(f'<variable formalParameter="{p}"><connectionPointOut/></variable>' for p in outputs)
    instance_attr = f' instanceName="{instance}"' if instance else ''
    return f'<block localId="{lid}" typeName="{typ}" executionOrderId="{order}"{instance_attr}><inputVariables>{ports}</inputVariables><outputVariables>{outs}</outputVariables></block>'


def out(lid, name, src, param='OUT', order=0):
    return f'<outVariable localId="{lid}" executionOrderId="{order}"><expression>{name}</expression><connectionPointIn><connection refLocalId="{src}" formalParameter="{param}"/></connectionPointIn></outVariable>'


def coil(lid, name, src, *, storage='none', negated=False):
    return f'<coil localId="{lid}" storage="{storage}" negated="{str(negated).lower()}"><variable>{name}</variable><connectionPointIn><connection refLocalId="{src}"/></connectionPointIn><connectionPointOut/></coil>'


def continuation_graph():
    return inp(1, 'A') + '<connector localId="2" name="bus"><connectionPointIn><connection refLocalId="1"/></connectionPointIn></connector><continuation localId="3" name="bus"><connectionPointOut/></continuation>' + out(4, 'Y', 3, '')


def fixtures():
    # name, graph, variables (name/type/init), post-first-scan assertions, expected error
    boolean = [('A', 'BOOL', 'FALSE'), ('Y', 'BOOL', 'FALSE')]
    duplicate = inp(1, 'A') + block(40, 'NOT', [('IN', 1, '')]) + block(50, 'AND', [('IN1', 40, 'OUT'), ('IN2', 40, 'OUT')]) + out(2, 'Y', 50)
    yield 'duplicate_dependency', duplicate, boolean, 'CHECK(V(Y) == 1); V(A)=1; config_run__(1); CHECK(V(Y)==0);', ''
    # Numbering and document order must not change a DAG's behavior.
    yield 'reversed_document_order', ''.join(ET.tostring(e, encoding='unicode') for e in reversed(list(ET.fromstring('<FBD>'+duplicate+'</FBD>')))), boolean, 'CHECK(V(Y)==1);', ''
    for typ, initial, increment, next_value in [('INT', '1', 'INT#1', '2'), ('DINT', '70000', 'DINT#1', '70001'), ('REAL', '1.5', 'REAL#0.5', '2.0')]:
        graph = inp(1, 'X') + inp(3, increment) + block(2, 'ADD', [('IN1', 1, ''), ('IN2', 3, '')]) + out(4, 'X', 2) + out(5, 'Y', 2)
        yield 'shared_'+typ.lower(), graph, [('X', typ, initial), ('Y', typ, '0.0' if typ == 'REAL' else '0')], f'CHECK(V(X)=={next_value} && V(Y)=={next_value}); config_run__(1); CHECK(V(X)==V(Y));', ''
    graph = inp(1, 'X') + inp(3, 'INT#1') + block(2, 'ADD', [('IN1', 1, ''), ('IN2', 3, '')]) + block(6, 'ADD', [('IN1', 2, 'OUT'), ('IN2', 3, '')]) + out(4, 'X', 6) + out(5, 'Y', 6)
    yield 'shared_indirect', graph, [('X', 'INT', '1'), ('Y', 'INT', '0')], 'CHECK(V(X)==3 && V(Y)==3);', ''
    graph = inp(1, 'INT#2') + inp(2, 'INT#3') + block(3, 'ADD', [('IN1', 1, ''), ('IN2', 2, '')], ('ENO', 'OUT')) + out(4, 'Y', 3)
    yield 'function_eno_first', graph, [('Y', 'INT', '0')], 'CHECK(V(Y)==5);', ''
    yield 'case_insensitive_ports', graph.replace('formalParameter="OUT"', 'formalParameter="out"').replace('formalParameter="IN1"', 'formalParameter="in1"'), [('Y', 'INT', '0')], 'CHECK(V(Y)==5);', ''
    yield 'connector', continuation_graph(), [('A', 'BOOL', 'TRUE'), ('Y', 'BOOL', 'FALSE')], 'CHECK(V(Y)); V(A)=0; config_run__(1); CHECK(!V(Y));', ''
    # Chain and branching after each coil must propagate unmodified rung power.
    for name, storage, negated in [('normal', 'none', False), ('negated', 'none', True), ('set', 'set', False), ('reset', 'reset', False)]:
        graph = inp(1, 'A') + coil(2, 'Y', 1, storage=storage, negated=negated) + coil(3, 'Z', 2) + coil(4, 'W', 2)
        first = 0 if negated or storage == 'reset' else 1
        second = 1 if negated or storage == 'set' else 0
        check = f'CHECK(V(Y)=={first} && V(Z)==1 && V(W)==1); V(A)=0; config_run__(1); CHECK(V(Y)=={second} && !V(Z) && !V(W));'
        yield 'coil_'+name, graph, [('A', 'BOOL', 'TRUE'), ('Y', 'BOOL', 'FALSE'), ('Z', 'BOOL', 'FALSE'), ('W', 'BOOL', 'FALSE')], check, ''
    yield 'coil_alias', inp(1, 'A') + coil(2, 'A', 1, negated=True) + coil(3, 'Z', 2), [('A', 'BOOL', 'TRUE'), ('Z', 'BOOL', 'FALSE')], 'CHECK(!V(A) && V(Z));', ''
    # Feedback is captured before executing the graph; the downstream node also
    # reads the new inOutVariable value on a distinct, non-feedback edge.
    feedback = '<inOutVariable localId="10"><expression>X</expression><connectionPointIn><connection refLocalId="20" formalParameter="OUT"/></connectionPointIn><connectionPointOut/></inOutVariable>'
    graph = feedback + inp(1, 'INT#1') + block(20, 'ADD', [('IN1', 10, ''), ('IN2', 1, '')]) + block(2, 'ADD', [('IN1', 10, ''), ('IN2', 1, '')]) + out(3, 'Y', 2)
    yield 'feedback_and_downstream', graph, [('X', 'INT', '0'), ('Y', 'INT', '0')], 'CHECK(V(X)==1 && V(Y)==2); config_run__(1); CHECK(V(X)==2 && V(Y)==3);', ''
    graph = inp(1, 'INT#1') + inp(2, 'INT#2') + out(10, 'Y', 1, '', 2) + out(20, 'Y', 2, '', 1)
    yield 'explicit_order', graph, [('Y', 'INT', '0')], 'CHECK(V(Y)==1);', ''
    collision = duplicate.replace('A</expression>', 'TIZI_VALUE40</expression>')
    yield 'temporary_collision', collision, [('TIZI_VALUE40', 'BOOL', 'FALSE'), ('Y', 'BOOL', 'FALSE')], 'CHECK(V(Y)==1 && V(TIZI_VALUE40)==0);', ''
    yield 'user_function', inp(1, 'X') + block(2, 'Twice', [('N', 1, '')]) + out(3, 'X', 2) + out(4, 'Y', 2), [('X', 'DINT', '40000'), ('Y', 'DINT', '0')], 'CHECK(V(X)==80000 && V(Y)==80000);', ''

    # Failed conversions must identify their cause and return no partial ST.
    yield 'unknown_port', inp(1, 'A') + block(2, 'NOT', [('IN', 1, '')]) + out(3, 'Y', 2, 'MISSING'), boolean, '', 'unknown output port'
    yield 'missing_reference', out(1, 'Y', 999), boolean, '', 'source localId 999'
    yield 'invalid_reference', out(1, 'Y', 'garbage'), boolean, '', 'Invalid refLocalId'
    yield 'duplicate_id', inp(1, 'A') + out(1, 'Y', 1, ''), boolean, '', 'duplicate localId'
    yield 'unsupported_node', '<jump localId="7" label="foo"/>', boolean, '', 'Unsupported graphical element'
    yield 'missing_connector', '<continuation localId="1" name="absent"/>' + out(2, 'Y', 1, ''), boolean, '', 'connector absent not found'
    yield 'combinational_cycle', block(1, 'NOT', [('IN', 2, 'OUT')]) + block(2, 'NOT', [('IN', 1, 'OUT')]) + out(3, 'Y', 1), boolean, '', 'Unresolved graph cycle'
    yield 'conflicting_order', inp(1, 'A') + block(2, 'NOT', [('IN', 1, '')], order=2) + out(3, 'Y', 2, order=1), boolean, '', 'conflicting executionOrderId'
    yield 'duplicate_order', inp(1, 'A') + block(2, 'NOT', [('IN', 1, '')], order=1) + out(3, 'Y', 2, order=1), boolean, '', 'Duplicate executionOrderId'
    yield 'unknown_input', inp(1, 'A') + block(2, 'NOT', [('BROKEN', 1, '')]) + out(3, 'Y', 2), boolean, '', 'unknown input port'
    yield 'invented_output', inp(1, 'A') + block(2, 'NOT', [('IN', 1, '')], ('BOGUS',)) + out(3, 'Y', 2, 'BOGUS'), boolean, '', 'unknown output port'
    yield 'unknown_function', inp(1, 'A') + block(2, 'MISSING_FUNCTION', [('IN', 1, '')]) + out(3, 'Y', 2), boolean, '', 'unknown function/FB type'
    yield 'function_eno_used', inp(1, 'A') + block(2, 'NOT', [('IN', 1, '')], ('ENO', 'OUT')) + out(3, 'Y', 2, 'ENO'), boolean, '', 'auxiliary function output'
    yield 'wrong_source_direction', inp(1, 'A') + out(2, 'A', 1, '') + out(3, 'Y', 2, ''), boolean, '', 'has no output'


def review_cases(debug):
    boolean = [('A', 'BOOL', 'TRUE'), ('Y', 'BOOL', 'FALSE')]
    rail = '<leftPowerRail localId="1"><connectionPointOut/></leftPowerRail>'
    contact = ('<contact localId="2"><variable>A</variable><connectionPointIn>'
               '<connection refLocalId="1"/></connectionPointIn><connectionPointOut/></contact>')
    second = contact.replace('localId="2"', 'localId="3"').replace('refLocalId="1"', 'refLocalId="2"')
    yield 'coil_prec', rail + contact.replace('>A<','>FALSE<') + second.replace('>A<','>FALSE OR A<') + coil(4,'Y',3), boolean, 'CHECK(!V(Y));', ''
    negated = contact.replace('<contact ', '<contact negated="true" ').replace('>A<', '>A AND FALSE<')
    yield 'coil_negated_expr', rail + negated + coil(3,'Y',2), boolean, 'CHECK(V(Y));', ''
    # Read A before a different output overwrites it, then use that earlier signal.
    source = inp(1, 'A').replace('<inVariable ', '<inVariable executionOrderId="1" ')
    graph = source + inp(2,'FALSE') + out(3,'A',2,'',2) + out(4,'Y',1,'',3)
    checks = 'CHECK(!V(A) && V(Y));' + ('CHECK(V(TIZI_DEBUG_1));' if debug else '')
    yield 'later_write', graph, boolean, checks, ''
    yield 'coil_later_write', rail + contact + inp(3,'FALSE') + out(4,'A',3,'') + coil(5,'Y',2), boolean, 'CHECK(!V(A) && V(Y));', ''

    # Both transition actions are active. One graphical trigger must receive
    # exactly one call per scan, even though the first branch masks the pulse.
    def cp(i, port=''):
        return f'<connectionPointIn><connection refLocalId="{i}" formalParameter="{port}"/></connectionPointIn>'
    def condition(ref, port):
        return '<condition>' + cp(ref,port) + '</condition>'
    graph = (inp(1,'A') + block(2,'R_TRIG',[('CLK',1,'')],('Q',),instance='TriggerX')
             + inp(3,'FALSE') + block(4,'AND',[('IN1',2,'Q'),('IN2',3,'')])
             + '<step localId="5" name="Start" initialStep="true"/><selectionDivergence localId="6">' + cp(5) + '</selectionDivergence>'
             + '<transition localId="7" priority="1">' + cp(6) + condition(4,'OUT') + '</transition>'
             + '<transition localId="8" priority="2">' + cp(6) + condition(2,'Q') + '</transition>'
             + '<step localId="9" name="Hold">' + cp(7) + '</step><step localId="10" name="Active">' + cp(8) + '</step>'
             + '<actionBlock localId="11">' + cp(10) + '<action localId="0" qualifier="N"><inline><ST><p>Y := TRUE;</p></ST></inline></action></actionBlock>')
    variables = boolean + [('TriggerX','R_TRIG','')]
    check = 'CHECK(!V(Y)); config_run__(1); CHECK(V(Y));'
    yield 'sfc_shared', graph, variables, check, ''
    yield 'sfc_control', graph.replace(cp(2,'Q'),cp(3),1), variables, check, ''
    yield 'sfc_shared_late', graph, [('A','BOOL','FALSE')] + variables[1:], 'CHECK(!V(Y)); V(A)=1; config_run__(1); CHECK(!V(Y)); config_run__(2); CHECK(V(Y));', ''
    for reset, output in [(3, 4), (4, 3)]:
        graph = rail + contact + coil(reset, 'A', 2, storage='reset') + coil(output, 'Y', 2)
        yield f'coil_branch_{reset}', graph, boolean, 'CHECK(!V(A) && V(Y)); config_run__(1); CHECK(!V(Y));', ''
    floating = contact.replace('<connection refLocalId="1"/>', '')
    yield 'coil_open', rail + floating + coil(3, 'Y', 2), boolean, '', 'missing input connection'
    yield 'coil_floating', coil(3, 'Y', 2).replace('<connection refLocalId="2"/>', ''), boolean, '', 'missing input connection'
    yield 'floating_out', '<outVariable localId="1"><expression>Y</expression></outVariable>', boolean, '', 'missing input connection'
    for edge in ['rising', 'falling']:
        pulse = coil(3, 'Y', 2).replace('<coil', f'<coil edge="{edge}"')
        rising = int(edge == 'rising')
        checks = (f'CHECK(V(Y)=={rising} && V(Z)); config_run__(1); CHECK(!V(Y) && V(Z));'
                  f'V(A)=0; config_run__(2); CHECK(V(Y)=={1-rising} && !V(Z));'
                  f'config_run__(3); CHECK(!V(Y)); V(A)=1; config_run__(4); CHECK(V(Y)=={rising});')
        yield 'coil_'+edge, rail + contact + pulse + coil(4, 'Z', 3), boolean + [('Z','BOOL','FALSE')], checks, ''
        chart = ('<step localId="1" name="Start" initialStep="true"/>'
                 + floating.replace('<contact', f'<contact edge="{edge}"') +
                 '<transition localId="3"><connectionPointIn><connection refLocalId="1"/></connectionPointIn>'
                 '<condition><connectionPointIn><connection refLocalId="2"/></connectionPointIn></condition></transition>'
                 '<step localId="4" name="Active"><connectionPointIn><connection refLocalId="3"/></connectionPointIn></step>'
                 '<actionBlock localId="5"><connectionPointIn><connection refLocalId="4"/></connectionPointIn>'
                 '<action localId="0" qualifier="N"><inline><ST><p>Y := TRUE;</p></ST></inline></action></actionBlock>'
                 '<transition localId="6"><connectionPointIn><connection refLocalId="4"/></connectionPointIn>'
                 '<condition><inline><ST><p>TRUE</p></ST></inline></condition></transition>'
                 '<jumpStep localId="7" targetName="Start"><connectionPointIn><connection refLocalId="6"/></connectionPointIn></jumpStep>')
        checks = (f'CHECK(!V(Y)); config_run__(1); CHECK(!V(Y)); V(A)={rising}; config_run__(2); CHECK(V(Y));'
                  'config_run__(3); V(Y)=0; config_run__(4); CHECK(!V(Y));'
                  f'V(A)={1-rising}; config_run__(5); CHECK(!V(Y)); V(A)={rising}; config_run__(6); CHECK(V(Y));')
        variables = [('A','BOOL', 'FALSE' if rising else 'TRUE'), boolean[1]]
        yield 'sfc_'+edge, chart, variables, checks, ''
        if rising:
            yield 'sfc_numeric_start', chart.replace('initialStep="true"', 'initialStep="1"'), variables, checks, ''
            def with_condition(elements):
                return chart.replace(floating.replace('<contact', '<contact edge="rising"'), elements).replace(
                    '<condition><connectionPointIn><connection refLocalId="2"/>',
                    '<condition><connectionPointIn><connection refLocalId="9" formalParameter="OUT"/>')
            xor = inp(2,'A') + inp(8,'FALSE') + block(9,'XOR',[('IN1',2,''),('IN2',8,'')])
            xor = xor.replace('<variable formalParameter="IN1"', '<variable negated="1" formalParameter="IN1"')
            yield 'sfc_xor_input', with_condition(xor), variables, 'CHECK(V(Y));', ''
            xor = xor.replace('<variable formalParameter="OUT"', '<variable negated="true" formalParameter="OUT"')
            yield 'sfc_xor_pins', with_condition(xor), variables, 'CHECK(!V(Y)); V(A)=1; config_run__(1); CHECK(V(Y));', ''
            greater = inp(2,'INT#5') + inp(8,'INT#3') + block(9,'GT',[('IN1',2,''),('IN2',8,'')])
            yield 'sfc_comparison', with_condition(greater), variables, 'CHECK(V(Y));', ''
        reentry = (f'V(A)={rising}; config_run__(1); CHECK(V(Y)); V(A)={1-rising}; config_run__(2);'
                   f'V(Y)=0; V(A)={rising}; config_run__(3); CHECK(V(Y));')
        yield 'sfc_reentry_'+edge, chart, variables, reentry, ''
        fb = block(8, 'R_TRIG', [('CLK', 2, '')], ('Q',), instance='TriggerX')
        delayed = chart.replace('<transition localId="3">', fb + '<transition localId="3">').replace(
            '<condition><connectionPointIn><connection refLocalId="2"/>',
            '<condition><connectionPointIn><connection refLocalId="8" formalParameter="Q"/>')
        if rising:
            inverse = delayed.replace('<variable formalParameter="Q"', '<variable negated="true" formalParameter="Q"')
            yield 'sfc_fb_inverted', inverse, variables + [('TriggerX','R_TRIG','')], 'CHECK(!V(Y)); config_run__(1); CHECK(V(Y));', ''
        # A condition FB runs as a step action. Its Q is consumed on the next scan.
        checks = (f'CHECK(!V(Y)); V(A)={rising}; config_run__(1); CHECK(!V(Y)); config_run__(2); CHECK(V(Y));'
                  f'V(Y)=0; config_run__(3); config_run__(4); CHECK(!V(Y)); V(A)={1-rising}; config_run__(5);'
                  f'V(A)={rising}; config_run__(6); CHECK(!V(Y)); config_run__(7); CHECK(V(Y));')
        yield 'sfc_fb_'+edge, delayed, variables + [('TriggerX', 'R_TRIG', '')], checks, ''
        for storage in ('set', 'reset', 'none'):
            negated = storage == 'none'
            combined = coil(3, 'Y', 2, storage=storage, negated=negated).replace('<coil', f'<coil edge="{edge}"')
            value = int(storage == 'set')
            checks = (f'CHECK(V(Y)=={1-value}); V(A)={rising}; config_run__(1); CHECK(V(Y)=={value} && V(Z)=={rising});'
                      f'V(Y)={1-value}; config_run__(2); CHECK(V(Y)=={1-value});')
            yield 'coil_'+edge+'_'+storage, rail + contact + combined + coil(4,'Z',3), [
                variables[0], ('Y','BOOL','FALSE' if value else 'TRUE'), ('Z','BOOL','FALSE')], checks, ''
        inverted = coil(3, 'Y', 2, storage='set').replace('<coil', f'<coil edge="{edge}"').replace('negated="false"', 'negated="1"')
        # Negation applies to the pulse before storage. During the pulse Y
        # stays cleared, then is latched on the next steady scan.
        checks = (f'CHECK(V(Y)); V(Y)=0; V(A)={rising}; config_run__(1); CHECK(!V(Y));'
                  'config_run__(2); CHECK(V(Y));')
        yield 'coil_inverted_set_'+edge, rail + contact + inverted, variables, checks, ''
    yield 'coil_invalid_edge', rail + contact + coil(3,'Y',2).replace('<coil','<coil edge="invalid"'), boolean, '', 'unsupported edge'
    yield 'coil_unknown_start', floating + coil(3, 'Y', 2), boolean, '', 'missing input connection'
    graph = inp(1, 'A') + block(2, 'NOT', [('IN', 1, '')]) + out(3, 'Y', 2)
    for port in ['IN', 'OUT']:
        pin = graph.replace(f'variable formalParameter="{port}"', f'variable negated="true" formalParameter="{port}"')
        yield 'negated_pin_' + port, pin, boolean, 'CHECK(V(Y));', ''
    graph = inp(1, 'A AND FALSE').replace('<inVariable', '<inVariable negated="true"') + out(2, 'Y', 1, '')
    yield 'negated_expr', graph, boolean, 'CHECK(V(Y));', ''
    check = 'CHECK(!V(Y));' + ('CHECK(!V(TIZI_DEBUG_1));' if debug else '')
    yield 'negated_wire', graph.replace('A AND FALSE', 'A'), boolean, check, ''
    check = 'CHECK(V(Y)==55);' + ('CHECK(V(TIZI_DEBUG_3)==55);' if debug else '')
    yield 'integer_alias', continuation_graph(), [('A', 'INT', '55'), ('Y', 'INT', '0')], check, ''
    graph = inp(1, 'A') + inp(2, 'A') + out(3, 'Y', 1, '').replace(
        '</connectionPointIn>', '<connection refLocalId="2"/></connectionPointIn>')
    yield 'numeric_parallel', graph, [('A', 'INT', '1'), ('Y', 'INT', '0')], '', 'multiple sources require BOOL'
    yield 'bool_parallel', graph, boolean, 'CHECK(V(Y));', ''

    ints = [('A', 'INT', '3'), ('Y', 'INT', '0')]
    for name, expr, value in [
            ('arithmetic', '(A + INT#1) * 2', 8),
            ('selection', 'SEL(A > INT#0, INT#0, ABS(-A) + INT#1)', 4),
            ('conversion', 'DINT_TO_INT(INT_TO_DINT(A) + DINT#7)', 10)]:
        graph = inp(1, expr) + out(2, 'A', 1, '') + out(3, 'Y', 1, '')
        check = f'CHECK(V(A)=={value} && V(Y)=={value});'
        if debug: check += 'CHECK(V(TIZI_DEBUG_1)==V(Y));'
        yield 'expr_'+name, graph, ints, check, ''
    graph = continuation_graph().replace('>A</expression>', '>INT#2 &lt; A AND NOT (A = INT#0)</expression>')
    check = 'CHECK(V(Y)); V(A)=0; config_run__(1); CHECK(!V(Y));'
    if debug: check += 'CHECK(!V(TIZI_DEBUG_1) && !V(TIZI_DEBUG_3));'
    yield 'expr_comparison', graph, [ints[0], boolean[1]], check, ''
    graph = inp(1, '(A + 1)') + inp(2, 'MAX(A, INT#5)') + block(3, 'ADD', [('IN1',1,''),('IN2',2,'')]) + out(4,'Y',3)
    yield 'expr_generic', graph, ints, 'CHECK(V(Y)==9);', ''
    yield 'expr_unknown', inp(1, 'A + Missing') + out(2,'A',1,'') + out(3,'Y',1,''), ints, '', 'cannot infer shared signal'

    constants = [('Y','INT','0'), ('Z','INT','0')]
    check = 'CHECK(V(Y)==1 && V(Z)==1);'
    graph = continuation_graph().replace('>A</expression>', '>1</expression>') + out(5,'Z',3,'')
    yield 'literal_alias', graph, constants, check, ''
    yield 'literal_direct', inp(1,'1') + out(2,'Y',1,'') + out(3,'Z',1,''), constants, check, ''
    check = 'CHECK(V(Y)==18446744073709551615ULL);' + ('CHECK(V(TIZI_DEBUG_1)==V(Y));' if debug else '')
    yield 'literal_range', inp(1,'18446744073709551615') + out(2,'Y',1,''), [('Y','ULINT','0')], check, ''
    yield 'literal_range_alias', continuation_graph().replace('>A</expression>', '>18446744073709551615</expression>'), [('Y','ULINT','0')], check, ''

    io = ('<block localId="2" typeName="Increment" instanceName="Change"><inOutVariables>'
          '<variable formalParameter="Value"><connectionPointIn><connection refLocalId="1"/></connectionPointIn>'
          '<connectionPointOut/></variable></inOutVariables></block>')
    variables = ints + [('Change','Increment',''), ('Z','INT','0')]
    graph = inp(1,'A') + io + out(3,'Y',2,'Value')
    yield 'io_block', graph, variables, 'CHECK(V(A)==4 && V(Y)==4); config_run__(1); CHECK(V(A)==5 && V(Y)==5);', ''
    yield 'io_shared', graph + out(4,'Z',1,''), variables, 'CHECK(V(A)==4 && V(Y)==4 && V(Z)==3);', ''
    yield 'io_constant', inp(1,'INT#3') + io, variables, '', 'requires a writable'

    array = inp(1,'INT#7') + block(2,'MakePair',[('N',1,'')]) + out(3,'Y',2)
    yield 'array_return', array, [('Y','ARRAY [0..1] OF INT','')], 'CHECK(V(Y).table[0]==7 && V(Y).table[1]==8);', ''

    def trigger(i):
        return block(i, 'R_TRIG', [('CLK', 1, '')], ('Q',), instance='TriggerX')
    graph = inp(1, 'A') + trigger(2) + out(4, 'Y', 2, 'Q')
    yield 'missing_instance', graph, boolean, '', 'undeclared instance'
    yield 'wrong_instance', graph, boolean + [('TriggerX', 'F_TRIG', '')], '', 'declared as F_TRIG'
    yield 'reused_instance', graph + trigger(3), boolean + [('TriggerX', 'R_TRIG', '')], 'CHECK(V(Y)); config_run__(1); CHECK(!V(Y));', ''


def project_xml(name, graph, variables, native):
    lang = 'LD' if name.startswith('coil_') else 'SFC' if name.startswith('sfc_') else 'FBD'
    array = '<array><dimension lower="0" upper="1"/><baseType><INT/></baseType></array>'
    pair_body = 'Items[0] := N; Items[1] := N + 1; MakePair := Items;'
    if native:
        root = ET.Element('TiZiProject')
        if name == 'array_return':
            f = ET.SubElement(root,'pou',name='MakePair',type='function',language='ST',returnType='ARRAY [0..1] OF INT')
            vs = ET.SubElement(f, 'variables')
            ET.SubElement(vs, 'var', name='N', type='INT', **{'class':'Input'})
            ET.SubElement(vs, 'var', name='Items', type='ARRAY [0..1] OF INT', **{'class':'Local'})
            ET.SubElement(f, 'code').text = pair_body
        if name.startswith('io_'):
            f = ET.SubElement(root, 'pou', name='Increment', type='functionBlock', language='ST')
            vs = ET.SubElement(f,'variables')
            ET.SubElement(vs,'var',name='Value',type='INT', **{'class':'InOut'})
            ET.SubElement(f,'code').text = 'Value := Value + 1;'
        if name == 'library_function_io':
            f = ET.SubElement(root, 'pou', name='UpdateCount', type='function', language='ST', returnType='INT')
            vs = ET.SubElement(f, 'variables')
            for pin, scope in [('N','Input'), ('State','InOut'), ('Twice','Output')]:
                ET.SubElement(vs, 'var', name=pin, type='INT', **{'class':scope})
            ET.SubElement(f, 'code').text = 'State := State + 1; Twice := N * 2; UpdateCount := N + State;'
        if name == 'user_function':
            f = ET.SubElement(root, 'pou', name='Twice', type='function', language='ST', returnType='DINT')
            vs = ET.SubElement(f, 'variables'); ET.SubElement(vs, 'var', name='N', type='DINT', **{'class': 'Input'})
            ET.SubElement(f, 'code').text = 'Twice := N * 2;'
        p = ET.SubElement(root, 'pou', name='main', type='program', language=lang)
        vs = ET.SubElement(p, 'variables')
        for n, t, i in variables: ET.SubElement(vs, 'var', name=n, type=t, init=i, **{'class': 'Local'})
        lang = p.get('language'); ET.SubElement(p, 'graphical').text = lang + '\n<' + lang + '>' + graph + '</' + lang + '>'
    else:
        root = ET.Element('project'); pous = ET.SubElement(ET.SubElement(root, 'types'), 'pous')
        if name == 'array_return':
            f = ET.SubElement(pous,'pou',name='MakePair',pouType='function')
            f.append(ET.fromstring(f'<interface><returnType>{array}</returnType><inputVars><variable name="N"><type><INT/></type></variable></inputVars>'
                                   f'<localVars><variable name="Items"><type>{array}</type></variable></localVars></interface>'))
            ET.SubElement(ET.SubElement(ET.SubElement(f,'body'),'ST'),'p').text = pair_body
        if name.startswith('io_'):
            f = ET.SubElement(pous, 'pou', name='Increment', pouType='functionBlock')
            vs = ET.SubElement(ET.SubElement(f,'interface'),'inOutVars')
            v = ET.SubElement(vs,'variable',name='Value')
            ET.SubElement(ET.SubElement(v,'type'),'INT')
            ET.SubElement(ET.SubElement(ET.SubElement(f,'body'),'ST'),'p').text = 'Value := Value + 1;'
        if name == 'user_function':
            f = ET.SubElement(pous, 'pou', name='Twice', pouType='function'); interface = ET.SubElement(f, 'interface')
            ET.SubElement(ET.SubElement(interface, 'returnType'), 'DINT')
            v = ET.SubElement(ET.SubElement(interface, 'inputVars'), 'variable', name='N'); ET.SubElement(ET.SubElement(v, 'type'), 'DINT')
            ET.SubElement(ET.SubElement(ET.SubElement(f, 'body'), 'ST'), 'p').text = 'Twice := N * 2;'
        p = ET.SubElement(pous, 'pou', name='main', pouType='program')
        vs = ET.SubElement(ET.SubElement(p, 'interface'), 'localVars')
        for n, t, i in variables:
            v = ET.SubElement(vs, 'variable', name=n)
            typ = ET.SubElement(v, 'type')
            if t == 'ARRAY [0..1] OF INT':
                typ.append(ET.fromstring(array))
            elif t in ('R_TRIG', 'F_TRIG', 'Increment'):
                ET.SubElement(typ, 'derived', name=t)
            else:
                ET.SubElement(typ, t)
            if i: ET.SubElement(ET.SubElement(v, 'initialValue'), 'simpleValue', value=i)
        ET.SubElement(p, 'body').append(ET.fromstring('<'+lang+'>'+graph+'</'+lang+'>'))
    return ET.ElementTree(root)


def run(command):
    return subprocess.run([str(x) for x in command], capture_output=True, text=True, timeout=30)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--stgen', type=Path, default=Path('/tmp/tizi-build-pipeline-test/stgen_cli'))
    parser.add_argument('--output', type=Path, default=Path('/tmp/openplc-graph-review'))
    parser.add_argument('--matiec', type=Path)
    parser.add_argument('--library', action='store_true')
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    matiec = args.matiec or root / 'editor/tools/matiec_linux'
    work = args.output.resolve(); work.mkdir(parents=True, exist_ok=True)
    cases = [(False, case) for case in fixtures()]
    cases.extend((debug, case) for debug in (False, True) for case in review_cases(debug))

    def check(job):
        native, debug, (name, graph, variables, assertion, error) = job
        case = name + ('_debug' if debug else '') + ('_native' if native else '_plcopen'); d = work / case; d.mkdir(exist_ok=True)
        xml = d / 'project.tizi'; project_xml(name, graph, variables, native).write(xml, encoding='utf-8')
        generated = run([args.stgen.resolve(), *(['--debug'] if debug else []), xml]); st = d / 'program.st'; st.write_text(generated.stdout)
        rec = {'case': case, 'generator_exit': generated.returncode, 'generator_error': generated.stderr.strip()}
        if error:
            rec['passes_expected_behavior'] = generated.returncode != 0 and not generated.stdout.strip() and error in generated.stderr and 'POU main' in generated.stderr
        elif generated.returncode == 0:
            compiled = run([matiec/'iec2c', '-p', '-i', '-I', matiec/'lib', '-T', d, st])
            rec['matiec_exit'] = compiled.returncode; rec['matiec_error'] = compiled.stderr.strip()
            if compiled.returncode == 0:
                harness = d/'test.c'
                scan = '' if assertion is None else 'config_run__(0);'+assertion
                harness.write_text('#include "iec_std_lib.h"\n#include "POUS.h"\nTIME __CURRENT_TIME; BOOL __DEBUG=0;\nextern MAIN RESOURCE1__MAIN_INSTANCE;\nextern void config_init__(void);extern void config_run__(unsigned long);\n#define V(n) RESOURCE1__MAIN_INSTANCE.n.value\n#define CHECK(c) do {if(!(c)) return __LINE__;} while(0)\nint main(void){config_init__();'+scan+'return 0;}\n')
                cc = run(['cc', '-w', '-I', matiec/'lib/C', '-I', d, harness, d/'config.c', d/'resource1.c', '-lm', '-o', d/'test'])
                rec['cc_exit'] = cc.returncode; rec['cc_error'] = cc.stderr.strip()
                if cc.returncode == 0: rec['expected_behavior_exit'] = run([d/'test']).returncode
            rec['passes_expected_behavior'] = rec.get('expected_behavior_exit') == 0
        else:
            rec['passes_expected_behavior'] = False
        return rec

    # Every case has its own compiler output directory. Keep results ordered.
    jobs = [(native, debug, case) for native in (True, False) for debug, case in cases]
    if args.library:
        from library_cases import library_cases
        jobs = [(True, True, case) for case in library_cases(inp, block, out)]
    with ThreadPoolExecutor(max_workers=3) as pool:
        results = list(pool.map(check, jobs))
    for rec in results:
        if not rec['passes_expected_behavior']: print(json.dumps(rec, ensure_ascii=False))
    (work/'compiler-results.json').write_text(json.dumps(results, ensure_ascii=False, indent=2))
    failures = sum(not r['passes_expected_behavior'] for r in results)
    print(f'{len(results)-failures}/{len(results)} graph semantics cases passed; artifacts: {work}')
    return 1 if failures else 0


if __name__ == '__main__':
    raise SystemExit(main())
