"""Regression tests for the editor's UCODE compiler."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
from tizi_ucode import compile_st
from tizi_resource import assemble, FIRMWARE


def source(body, declarations="", period="T#10ms"):
    return f"""PROGRAM main
VAR
    run AT %IX0.0 : BOOL;
    motor AT %QX0.0 : BOOL;
    {declarations}
END_VAR
{body}
END_PROGRAM
CONFIGURATION config
RESOURCE resource1 ON PLC
TASK tick(INTERVAL := {period}, PRIORITY := 0);
PROGRAM inst WITH tick : main;
END_RESOURCE
END_CONFIGURATION"""


class CompilerTests(unittest.TestCase):
    def test_ir_and_sections(self):
        from tizi_image import downgrade, upgrade, unpack, BUILD
        st = source("IF FALSE THEN motor := TRUE; ELSE motor := run; END_IF;")
        plain, _ = compile_st(st)
        opt, info = compile_st(st, optimize=True)
        self.assertLess(len(opt), len(plain))
        self.assertEqual(info["ir"]["optimization"]["removed"], 4)
        self.assertEqual(downgrade(upgrade(opt)), opt)
        image, info = compile_st(st, resource_format=2)
        self.assertEqual(unpack(image)[BUILD].hex(), info["build_id"])
        self.assertEqual(downgrade(image), plain)
        with self.assertRaisesRegex(ValueError, "expected BOOL"):
            compile_st(source("IF FALSE THEN motor := 5; END_IF;"), optimize=True)
        text = source("TIZI_VALUE1 := 2+3; a := TIZI_VALUE1; TIZI_VALUE2 := 1; b := TIZI_VALUE2;",
            "(* TIZI_TEMP *) TIZI_VALUE1:INT; (* TIZI_TEMP *) TIZI_VALUE2:INT; a:INT; b:INT;")
        _, info = compile_st(text, optimize=True)
        self.assertEqual(info["ir"]["optimization"]["reused"], 1)
        self.assertEqual(info["ir"]["optimization"]["folded"], 1)

    def test_graph_shared_inputs(self):
        graph = """<LD><leftPowerRail localId="1"/>
        <contact localId="2"><connectionPointIn><connection refLocalId="1"/></connectionPointIn><variable>run</variable></contact>
        <coil localId="0"><connectionPointIn><connection refLocalId="2"/></connectionPointIn><variable>motor</variable></coil>
        <coil localId="3" negated="true"><connectionPointIn><connection refLocalId="2"/></connectionPointIn><variable>off</variable></coil></LD>"""
        st = source("(* TIZI_LD 0 *)\nmotor := run;\n(* TIZI_LD 3 *)\noff := NOT run;", "off:BOOL;")
        image, info = compile_st(st, graph=graph)
        self.assertTrue(info["ir"]["direct_graph"])
        self.assertEqual(image, compile_st(st)[0])
        self.assertFalse(compile_st(st, graph=graph.replace('negated="true"', ''))[1]["ir"]["direct_graph"])

    def test_graph_zero_and_wide(self):
        graph = """<FBD><inVariable localId="1"><expression>a</expression></inVariable>
        <inVariable localId="2"><expression>b</expression></inVariable>
        <block localId="3" typeName="ADD"><inputVariables>
        <variable formalParameter="IN1"><connectionPointIn><connection refLocalId="1"/></connectionPointIn></variable>
        <variable formalParameter="IN2"><connectionPointIn><connection refLocalId="2"/></connectionPointIn></variable>
        </inputVariables></block><outVariable localId="0"><connectionPointIn><connection refLocalId="3"/></connectionPointIn>
        <expression>x</expression></outVariable></FBD>"""
        for kind in ("LINT","ULINT","LREAL"):
            text = source("(* TIZI_LD 0 *)\nx := a + b;", f"x:{kind};a:{kind};b:{kind};")
            for language in ("LD", "FBD"):
                image, meta = compile_st(text, graph=graph.replace("FBD",language))
                self.assertTrue(meta["ir"]["direct_graph"])
                self.assertEqual(meta["graph"][0]["node"], 0)
                self.assertEqual(image, compile_st(text)[0])
        _, meta = compile_st(source("motor := run;\n(* TIZI_LD 0 *)\nmotor := NOT run;"))
        self.assertGreater(meta["graph"][0]["start"], 0)

    def test_extended_addressing(self):
        for kind, prefix, count in (("BOOL", "M", 128), ("INT", "W", 64), ("REAL", "F", 32)):
            decl = " ".join(f"v{i} : {kind};" for i in range(count))
            text = source(f"v{count-1} := v0;", decl)
            image, info = compile_st(text)
            self.assertEqual(image[5], 13)
            self.assertEqual(info["symbols"][f"V{count-1}"], (kind, prefix + str(count-1)))
            self.assertEqual(info["memory"]["state"]["banks"][prefix]["used"], count)
            with self.assertRaisesRegex(ValueError, "instruction version: 13 required"):
                compile_st(text, instruction_limit=12)
        with self.assertRaisesRegex(ValueError, "state bytes: 138 required"):
            compile_st(source("v32 := v0;", " ".join(f"v{i} : REAL;" for i in range(33))), state_limit=134)

    def test_firmware_requirements(self):
        body = ("a(IN := run, PT := T#20ms); b(IN := a.Q, PT := T#0ms); "
                "a(IN := run, PT := T#10ms); motor := b.Q;")
        st = source(body, "a, b : TZ_DI_FILTER;")
        block = FIRMWARE["TZ_DI_FILTER"]
        for changed in (None, {"id": 1}, {"version": 2}, {"inputs": ["TIME", "BOOL"]},
                        {"output": "INT"}, {"state_bytes": 5}):
            target = {} if changed is None else {"TZ_DI_FILTER": {**block, **changed}}
            with self.subTest(changed=changed), self.assertRaisesRegex(ValueError, "TZ_DI_FILTER.*ABI v1"):
                compile_st(st, firmware=target)
        with self.assertRaisesRegex(ValueError, "instruction version: 17 required"):
            compile_st(st, firmware=FIRMWARE, instruction_limit=16)
        image, info = compile_st(st, firmware=FIRMWARE)
        self.assertEqual(image[5], 17)
        self.assertEqual([b["instance"] for b in info["firmware"]], ["INST.A", "INST.B"])
        self.assertEqual(info["memory"]["state"]["layout"]["firmware"]["bytes"], 12)
        self.assertEqual(info["memory"]["image"]["header_bytes"], 89)
        with self.assertRaisesRegex(ValueError, "state bytes"):
            compile_st(st, firmware=FIRMWARE, state_limit=info["state_bytes"] - 1)
        plain = source("motor := run;")
        self.assertEqual(compile_st(plain), compile_st(plain, firmware=FIRMWARE))

    def test_firmware_il_template(self):
        for args in ("run, T#20ms", "IN := run, PT := T#20ms"):
            il = source(f"CAL filt({args})\nLD filt.Q\nST motor", "filt : TZ_DI_FILTER;")
            image, info = compile_st(il, firmware=FIRMWARE)
            self.assertEqual(image[5], 17)
            self.assertEqual(info["firmware"][0]["instance"], "INST.FILT")

    def test_graph_instances(self):
        library = """FUNCTION_BLOCK Gate
VAR_INPUT signal : BOOL; END_VAR
VAR_OUTPUT outBit : BOOL; END_VAR
(* TIZI_LD 1 *)
(* TIZI_WIRE 1 Q 2 IN *)
(* TIZI_LD 2 *)
outBit := NOT signal;
END_FUNCTION_BLOCK
"""
        program = source("first(signal := run); second(signal := first.outBit); motor := second.outBit;",
                         "first : Gate; second : Gate;")
        image, info = compile_st(library + program)
        wires = [loc for loc in info["graph"] if "src" in loc]
        self.assertEqual([info["frames"][loc["frame"]]["path"] for loc in wires],
                         ["INST.FIRST", "INST.SECOND"])
        self.assertLess(wires[0]["start"], wires[1]["start"])
        for loc in wires:
            self.assertEqual((loc["output"], loc["input"]), ("Q", "IN"))
            self.assertLess(loc["start"], loc["end"])
            self.assertTrue(any(i["start"] == loc["start"] and i["node"] == 2
                                for i in info["instructions"]))
        self.assertEqual(image, compile_st(library.replace("(* TIZI_WIRE 1 Q 2 IN *)", "") + program)[0])

    def test_project_linking(self):
        library = """FUNCTION_BLOCK Add
VAR_INPUT n : INT; END_VAR
VAR_OUTPUT value : INT; END_VAR
value := value + n;
END_FUNCTION_BLOCK
FUNCTION inc : INT
VAR_INPUT n : INT; END_VAR
VAR local : INT := 1; END_VAR
inc := local + n;
END_FUNCTION
"""
        body = "first(n := inc(2)); second(n := inc(inc(first.value)), value => result);"
        program = source(body, "first : Add; second : Add; result : INT;")
        _, info = compile_st(library + program)
        self.assertNotEqual(info["symbols"]["INST.FIRST.VALUE"], info["symbols"]["INST.SECOND.VALUE"])
        self.assertEqual(len(info["instances"]), 6)
        self.assertEqual(info["tasks"][0]["programs"], [dict(path="INST", pou="MAIN")])
        for wrong, detail in (
                (library.replace("inc := local + n", "inc := inc(n)") + program, "recursive"),
                (library.replace("VAR_INPUT n : INT;", "VAR nested : Add;") + program, "recursive"),
                (library + program.replace("n := inc(2)", "bad := 1"), "invalid or duplicate"),
                (library + program.replace("inc(2)", "inc()"), "missing argument"),
                (library + program.replace("WITH tick", "WITH absent"), "unknown task"),
                (library + program.replace("value => result", "value => 1"), "writable variable"),
                (library + program.replace("first.value", "first.private"), "private port"),
                (library + library + program, "duplicate POU")):
            with self.subTest(detail=detail), self.assertRaisesRegex(ValueError, detail):
                compile_st(wrong)

    def test_il_instruction_locations(self):
        body = "LD counter\nADD 1\nST counter"
        image, info = compile_st(source(body, "counter : INT;"))
        equivalent = compile_st(source("counter := counter + 1;", "counter : INT;"))[0]
        self.assertEqual(image, equivalent)
        self.assertEqual([row["line"] for row in info["instructions"]], [7, 8, 9])

    def test_il_expression_and_jump_locations(self):
        body = "LD run\nANDN run\nSTN motor"
        image, info = compile_st(source(body))
        self.assertEqual(image, compile_st(source("motor := NOT (run AND NOT run);"))[0])
        # NOT on the right is evaluated first and saved into a scratch bit.
        self.assertEqual([r["line"] for r in info["instructions"]], [8, 8, 8, 7, 8, 9, 9])
        _, info = compile_st(source("LD run\nJMPC ok\nST motor\nok:\nST motor"))
        self.assertEqual([r["line"] for r in info["instructions"][:2]], [7, 8])

    def test_inline_stack_per_call_site(self):
        library = """FUNCTION inc : INT
VAR_INPUT n : INT; END_VAR
inc := n + 1;
END_FUNCTION
FUNCTION_BLOCK Counter
VAR_OUTPUT total : INT; END_VAR
total := inc(total);
END_FUNCTION_BLOCK
"""
        _, info = compile_st(library + source("a();\na();", "a : Counter;"))
        frames = info["frames"]
        calls = [frames[r["frame"]] for r in info["instructions"] if r["line"] == 3]
        self.assertEqual([call["pou"] for call in calls], ["INC", "INC"])
        parents = [frames[call["parent"]] for call in calls]
        self.assertEqual([row["path"] for row in parents], ["INST.A", "INST.A"])
        self.assertEqual([row["line"] for row in parents], [15, 16])
        self.assertTrue(all(frames[row["parent"]]["path"] == "INST" for row in parents))

    def test_task_and_il_validation(self):
        schedule = (Path(__file__).resolve().parents[2] / "runtime/tests/scheduled.st").read_text()
        for wrong, detail in (
                (schedule.replace("T#30ms", "T#0ms"), "period"),
                (schedule.replace("PROGRAM reader", "PROGRAM writer"), "duplicate program instance"),
                (schedule.replace("TASK slow", "TASK fast"), "duplicate task"),
                (schedule.replace("VAR_GLOBAL sharedCount : INT", "VAR_GLOBAL sharedCount : BOOL"), "incompatible external"),
                (schedule.replace("VAR_GLOBAL sharedCount", "VAR_GLOBAL CONSTANT sharedCount"), "constant is read-only"),
                (source("again:\nLD run\nJMPC missing\nST motor"), "backward IL jump")):
            with self.subTest(detail=detail), self.assertRaisesRegex(ValueError, detail):
                compile_st(wrong)

    def test_retained_instance_identity(self):
        block = """FUNCTION_BLOCK Cache
VAR RETAIN saved : INT; END_VAR
saved := saved + 1;
END_FUNCTION_BLOCK
"""
        def retained(name):
            _, meta = compile_st(block + source(name + "();", name + " : Cache;"))
            self.assertEqual(meta["memory"]["retain"]["variables"], ["INST." + name.upper() + ".SAVED"])
            return meta["memory"]["retain"]["layout_id"]
        self.assertNotEqual(retained("one"), retained("two"))

    def test_extended_integers(self):
        text = source("motor := run; a := SINT#-128; b := USINT#255; c := USINT_TO_UINT(b); "
                      "d := ADD(IN2 := UDINT#65536, IN1 := UINT_TO_UDINT(c), IN3 := 1); "
                      "motor := GT(d, UDINT#65535);",
                      "a : SINT; b : USINT; c : UINT; d : UDINT;")
        image, meta = compile_st(text)
        self.assertEqual(image, assemble("""
            LD I0
            ST Q0
            LD SINT:-128
            ST SI0
            LD USINT:255
            ST USI0
            LD USI0
            USINT_TO_UINT
            ST UI0
            LD UI0
            UINT_TO_UDINT
            ADD UDINT:65536
            ADD UDINT:1
            ST UDI0
            LD UDI0
            GT UDINT:65535
            ST Q0
            END"""))
        self.assertEqual(image[5], 12)
        self.assertEqual(image[50:52], b"\x11\x11")
        self.assertEqual(meta["state_bytes"], 14)
        self.assertEqual(meta["memory"]["image"]["header_bytes"], 52)
        with self.assertRaisesRegex(ValueError, "project.st:5:5: instruction version: 12 required"):
            compile_st(text, instruction_limit=11)
        with self.assertRaisesRegex(ValueError, "state bytes: 14 required"):
            compile_st(text, state_limit=13)
        retained = Path(__file__).resolve().parents[2] / "runtime/tests/integers.st"
        blob, meta = compile_st(retained.read_text())
        self.assertEqual(blob[46:50], bytes([1, 1, 1, 1]))
        self.assertEqual(meta["memory"]["retain"]["record_bytes"], 44)
        self.assertEqual(blob[56:60], bytes([128, 255, 255, 255]))

    def test_integer_conversion_matrix(self):
        banks = dict(SINT="SI", INT="W", DINT="D", USINT="USI", UINT="UI", UDINT="UDI")
        for src, src_bank in banks.items():
            for dest, dst_bank in banks.items():
                with self.subTest(src=src, dest=dest):
                    op = f"{src}_TO_{dest}"
                    text = source(f"motor := run; y := {op}(x);", f"x : {src}; y : {dest};")
                    expected = f"LD I0\nST Q0\nLD {src_bank}0\n{op}\nST {dst_bank}{int(src == dest)}\nEND"
                    self.assertEqual(compile_st(text)[0], assemble(expected))
        self.assertEqual(compile_st(source("motor := run; x := UDINT#16#FFFF_FFFF;", "x : UDINT;"))[0],
                         assemble("LD I0\nST Q0\nLD UDINT:4294967295\nST UDI0\nEND"))

    def test_integer_errors(self):
        for kind, invalid in (("SINT", -129), ("SINT", 128), ("USINT", -1), ("USINT", 256),
                              ("UINT", 65536), ("UDINT", 4294967296)):
            for stmt, decl in (("motor := run;", f"x : {kind} := {invalid};"),
                               (f"x := {kind}#{invalid};", f"x : {kind};")):
                with self.subTest(kind=kind, invalid=invalid), self.assertRaisesRegex(ValueError, "project.st:.*out of range"):
                    compile_st(source(stmt, decl))
        for stmt in ("x := y;", "x := x + y;", "x := USINT_TO_UINT(y);", "x := x AND x;"):
            with self.subTest(stmt=stmt), self.assertRaisesRegex(ValueError, "project.st:"):
                compile_st(source(stmt, "x : UINT; y : SINT;"))

    def test_expression_order(self):
        image, metadata = compile_st(source("""
            cnt := 1 + 2 * 3;
            IF run AND (cnt > -1) THEN motor := TRUE; ELSE motor := FALSE; END_IF;
        """, "cnt : INT;", "T#1s"))
        self.assertEqual(metadata["period_ms"], 1000)
        self.assertEqual(image, assemble("""
            LD INT:2
            MUL INT:3
            ST W1
            LD INT:1
            ADD W1
            ST W0
            LD W0
            GT INT:-1
            ST M0
            LD I0
            AND M0
            IF
            LD INT:0
            EQ INT:0
            ST Q0
            ELSE
            LD INT:0
            NE INT:0
            ST Q0
            END_IF
            END
        """, period_ms=1000))

    def test_allocation(self):
        image, meta = compile_st(source("motor := run AND ready;",
            "ready : BOOL := TRUE; spare AT %MX0.0 : BOOL; unused : DINT;"))
        self.assertEqual(meta["symbols"]["READY"], ("BOOL", "M1"))
        self.assertEqual(image[15], 2)
        self.assertEqual(meta["state_bytes"], 10)

    def test_bit_strings(self):
        text = source("""
            b := NOT(IN := b);
            w := AND(IN2 := 16#FF, IN1 := w, IN3 := WORD#8#377);
            d := (d XOR DWORD#16#8000_0000) OR 1;
            motor := (d > 16#7FFF_FFFF) AND (w = 0);
        """, """b AT %MB0 : BYTE := BYTE#2#1010_0101;
                w AT %MW1 : WORD := WORD#65535;
                d AT %MD3 : DWORD := 16#FFFF_FFFF;
                flag AT %MX7.7 : BOOL := TRUE;""")
        image, meta = compile_st(text)
        self.assertEqual(image[5], 8)
        self.assertEqual(image[20:29], bytes.fromhex("11 01 a5 ff ff ff ff ff ff"))
        self.assertEqual(meta["locations"]["FLAG"], "%MX7.7")
        self.assertEqual(meta["symbols"]["D"], ("DWORD", "UD0"))
        self.assertEqual(meta["state_bytes"], 13)
        rom = meta["memory"]["image"]
        self.assertEqual((rom["header_bytes"], rom["initial_bytes"]), (22, 7))
        self.assertEqual(len(image), 22 + 7 + rom["code_bytes"] + 4)
        with self.assertRaisesRegex(ValueError, "instruction version: 8 required"):
            compile_st(text, instruction_limit=7)
        with self.assertRaisesRegex(ValueError, "header .* CRC 26"):
            compile_st(text, image_limit=len(image)-1)
        with self.assertRaisesRegex(ValueError, "state bytes: 13 required"):
            compile_st(text, state_limit=12)
        image, _ = compile_st(source("motor := BYTE#255 = BYTE#16#FF;"))
        self.assertEqual(image[5], 8)
        self.assertEqual(image[20:22], bytes(2))

    def test_at_intervals(self):
        for first, second in (("%MX0.7 : BOOL", "%MB0 : BYTE"), ("%MW1 : WORD", "%MX2.0 : BOOL"),
                              ("%MD4 : DWORD", "%MW7 : WORD"), ("%MD4 : DWORD", "%MB5 : BYTE"),
                              ("%MB1 : BYTE", "%MB01 : BYTE"), ("%MX1.1 : BOOL", "%MX1.1 : BOOL")):
            for a, b in ((first, second), (second, first)):
                with self.assertRaisesRegex(ValueError, r"address .* for B conflicts with A AT .* on line"):
                    compile_st(source("motor := run;", f"a AT {a}; b AT {b};"))
        _, meta = compile_st(source("motor := run;", """
            tmp : BOOL; far AT %MX65535.7 : BOOL; near AT %MX0.0 : BOOL;
            x AT %MD65531 : DWORD; y AT %MX65535.6 : BOOL;"""))
        self.assertEqual(meta["symbols"]["NEAR"], ("BOOL", "M0"))
        self.assertEqual(meta["symbols"]["TMP"], ("BOOL", "M1"))
        self.assertEqual(meta["state_bytes"], 10)

    def test_bit_string_errors(self):
        for decl, body, error in (
                ("x : BYTE := 256;", "motor := run;", "out of range"),
                ("x : BYTE := WORD#1;", "motor := run;", "expected BYTE"),
                ("x : DWORD;", "x := 16#1_0000_0000;", "out of range"),
                ("x : WORD;", "x := 2#12;", "invalid base"),
                ("x : BYTE;", "x := -1;", "out of range"),
                ("x : BYTE;", "x := x AND WORD#1;", "expected BYTE"),
                ("x : WORD;", "x := x + 1;", "does not accept"),
                ("x : DWORD;", "x := TRUNC(1.5);", "integer result"),
                ("x AT %MW65535 : WORD;", "motor := run;", "address out of range"),
                ("x AT %QB0 : BYTE;", "motor := run;", "unsupported AT"),
                ("x AT %MB0 : WORD;", "motor := run;", "unsupported AT"),
                ("x AT %MX0.8 : BOOL;", "motor := run;", "unsupported AT"),
                ("".join(f"x{i} : DWORD;" for i in range(256)), "motor := run;", "UD slot capacity")):
            with self.subTest(decl=decl, body=body), self.assertRaisesRegex(ValueError, error):
                compile_st(source(body, decl))

    def test_retain_layout(self):
        text = (Path(__file__).resolve().parents[2] / "runtime/tests/retain.st").read_text()
        image, meta = compile_st(text)
        self.assertEqual(image[5], 9)
        self.assertEqual(image[22:30], bytes([1] * 8))
        retain = meta["memory"]["retain"]
        self.assertEqual(retain["layout_id"], image[30:46].hex())
        self.assertEqual((retain["data_bytes"], retain["record_bytes"]), (22, 54))
        self.assertEqual(meta["memory"]["image"]["header_bytes"], 46)
        self.assertEqual(meta["memory"]["image"]["initial_bytes"], 23)
        self.assertEqual(image[46:50], bytes.fromhex("07 00 fd ff"))
        for before, after in (("total + 1", "total + 3"), (":= 7;", ":= 99;"), ("total", "TOTAL")):
            self.assertEqual(compile_st(text.replace(before, after))[0][22:46], image[22:46])
        for before, after in (("total", "renamed"), ("sticky : BOOL", "sticky AT %MX0.0 : BOOL"),
                              ("inst WITH", "another WITH"), ("total : INT", "total : DINT")):
            self.assertNotEqual(compile_st(text.replace(before, after))[0][30:46], image[30:46])
        self.assertNotEqual(compile_st(text, project="Other")[0][30:46], image[30:46])
        with self.assertRaisesRegex(ValueError, "instruction version: 9 required"):
            compile_st(text, instruction_limit=8)
        plain = source("motor := run;", "v : INT := 0;")
        self.assertEqual(compile_st(plain)[0], compile_st(plain.replace("VAR\n", "VAR NON_RETAIN\n", 1))[0])
        initialized, info = compile_st(plain.replace(":= 0;", ":= -32768;"))
        self.assertEqual(initialized[22:48], bytes(25) + b"\x80")
        self.assertEqual(info["memory"]["retain"]["record_bytes"], 0)

    def test_retain_errors(self):
        for decl in ("t : TON;", "x AT %QX0.1 : BOOL;", "x AT %IX0.1 : BOOL;"):
            with self.assertRaisesRegex(ValueError, "RETAIN requires an internal scalar"):
                compile_st(source("motor := run;", "END_VAR VAR RETAIN " + decl))
        for decl in ("x : INT := 32768;", "x : DINT := -2147483649;", "x : INT := DINT#1;"):
            with self.assertRaisesRegex(ValueError, "initializer"):
                compile_st(source("motor := run;", decl))

    def test_shifts(self):
        code = source("""
            b := SHL(16#81, 1);
            d := ROR(N := k + DINT#1, IN := ROL(d, k));
            motor := SHR(run, 0);
        """, "b : BYTE; d : DWORD; k : DINT;")
        image, info = compile_st(code)
        self.assertEqual(image, assemble("""
            LD BYTE:129
            SHL INT:1
            ST B0
            LD D0
            ADD DINT:1
            ST D1
            LD UD0
            ROL D0
            ROR D1
            ST UD0
            LD I0
            SHR INT:0
            ST Q0
            END
        """))
        self.assertEqual(image[5], 10)
        self.assertEqual(info["memory"]["state"]["allocated_bytes"]["scratch"], 4)
        self.assertEqual(info["memory"]["image"]["inline_literal_bytes"], 9)
        self.assertEqual(info["memory"]["retain"]["record_bytes"], 0)
        with self.assertRaisesRegex(ValueError, "instruction version: 10 required"):
            compile_st(code, instruction_limit=9)
        large, _ = compile_st(source("motor := ROL(run, 2147483647);"))
        self.assertEqual(large, assemble("LD I0\nROL DINT:2147483647\nST Q0\nEND"))

    def test_shift_diagnostics(self):
        for body, error in (
                ("x := ROL(x, -1);", "N=-1"),
                ("x := SHR(x, DINT#-2147483648);", "N=-2147483648"),
                ("x := SHL(x, run);", "INT or DINT"),
                ("x := ROR(x, BYTE#1);", "INT or DINT"),
                ("x := ROR(x, 2147483648);", "out of range"),
                ("x := SHL(INT#1, 1);", "BOOL or a bit string"),
                ("x := SHR(DWORD#1, 1);", "expected WORD"),
                ("x := ROL(IN := x);", "requires IN, N"),
                ("x := SHL(IN := x, N := 1, N := 2);", "duplicate SHL input"),
                ("k := SHR(1, 1);", "BOOL or a bit string")):
            with self.subTest(body=body), self.assertRaisesRegex(ValueError, error):
                compile_st(source(body, "x : WORD; k : INT;"))

    def test_mod(self):
        decl = "a : INT; b : INT; result : INT;"
        expected = assemble("LD W0\nMOD W1\nST W2\nLD I0\nST Q0\nEND")
        self.assertEqual(expected[5], 11)
        for expr in ("a MOD b", "mod(a, b)", "MOD(IN2 := b, IN1 := a)"):
            image, _ = compile_st(source(f"result := {expr}; motor := run;", decl))
            self.assertEqual(image, expected)
        image, _ = compile_st(source("result := 2 + 7 * a MOD b MOD 5; motor := run;", decl))
        self.assertEqual(image, assemble("""
            LD INT:7
            MUL W0
            MOD W1
            MOD INT:5
            ST W3
            LD INT:2
            ADD W3
            ST W2
            LD I0
            ST Q0
            END
        """))
        with self.assertRaisesRegex(ValueError, "instruction version: 11 required"):
            compile_st(source("result := a MOD b;", decl), instruction_limit=10)

    def test_mod_diagnostics(self):
        for stmt, message in (
                ("x := x MOD DINT#1;", "expected INT"),
                ("x := MOD(IN1 := x);", "requires IN1, IN2"),
                ("x := MOD(x, 2, 3);", "requires IN1, IN2"),
                ("f := MOD(1, 2);", "MOD requires integer operands"),
                ("f := f MOD 3.5;", "MOD requires integer operands"),
                ("motor := run MOD run;", "MOD requires integer operands"),
                ("t := t MOD T#5ms;", "MOD requires integer operands"),
                ("d := MOD(d, DWORD#1);", "MOD requires integer operands")):
            with self.subTest(stmt=stmt), self.assertRaisesRegex(ValueError, message):
                compile_st(source(stmt, "x : INT; f : REAL; t : TIME; d : DWORD;"))

    def test_memory_report(self):
        image, meta = compile_st(source("""
            t(IN := run, PT := T#50ms);
            n := 1 + (2 * 3);
            n := 4 + (5 * 6);
            x := REAL#1.25;
            motor := run AND (x >= 1.0);
        """, """t : TON; n : INT; x : REAL := 0.5; mark AT %MX0.7 : BOOL;
                TIZI_VALUE5 : DINT; (* TIZI_TEMP *) TIZI_VALUE6 : REAL;"""))
        mem = meta["memory"]
        rom, ram = mem["image"], mem["state"]
        self.assertEqual(len(image), rom["used_bytes"])
        self.assertEqual(rom["header_bytes"] + rom["code_bytes"] + rom["initial_bytes"] + rom["crc_bytes"],
                         len(image))
        self.assertEqual(rom["initial_bytes"], 8)
        self.assertEqual(rom["inline_literal_bytes"], 4 + 6 * 2 + 2 * 4)
        self.assertEqual(rom["code_bytes"], meta["instructions"][-1]["end"] + 1)
        self.assertEqual(ram["fixed_bytes"], 6)
        self.assertEqual(ram["allocated_bytes"], dict(variables=10, instances=8, graph=4, scratch=2))
        self.assertEqual(ram["m_bits"], dict(variables=1, instances=1, graph=0, scratch=1))
        self.assertEqual(ram["banks"]["M"]["used"], 3)  # sparse M7, not 8 occupied bits
        self.assertEqual(ram["banks"]["W"]["slots"], {"W0": "variables", "W1": "scratch"})
        self.assertEqual(ram["banks"]["F"]["slots"]["F1"], "graph")
        self.assertEqual(ram["layout"]["MS"], dict(offset=18, bytes=4))
        self.assertEqual(ram["layout"]["F"], dict(offset=22, bytes=8))
        self.assertEqual(ram["used_bytes"], int.from_bytes(image[16:18], "little"))
        self.assertEqual(ram["used_bytes"], sum(v["bytes"] for v in ram["layout"].values()))
        self.assertEqual(mem["operand_stack_bytes"], 0)
        self.assertIsNone(mem["native_stack_bytes"])

    def test_memory_shared_slots(self):
        _, meta = compile_st(source("latch(S1 := run, R := motor); motor := latch.Q1;", "latch : SR;"))
        ram = meta["memory"]["state"]
        self.assertEqual(ram["fixed_bytes"], 4)
        self.assertEqual(ram["layout"]["history"]["bytes"], 0)
        self.assertEqual(ram["m_bits"]["instances"], 1)
        self.assertEqual(ram["used_bytes"], 4)
        repeated = Path(__file__).resolve().parents[2] / "runtime/tests/repeated.st"
        _, meta = compile_st(repeated.read_text(), di=8, do=8)
        ram = meta["memory"]["state"]
        self.assertEqual(ram["allocated_bytes"]["instances"], 48)
        self.assertEqual(ram["banks"]["E"]["slots"], {"E0": "instances"})
        self.assertEqual(ram["banks"]["C"]["used"], 3)
        self.assertEqual(ram["banks"]["MS"]["used"], 6)
        self.assertEqual(ram["banks"]["W"]["used"], 3)
        self.assertEqual(ram["used_bytes"], 54)

    def test_memory_budgets(self):
        program = source("motor := run;")
        _, meta = compile_st(program, image_limit=8192, state_limit=2048)
        mem = meta["memory"]
        self.assertEqual(mem["image"]["limit_bytes"], 8192)
        self.assertEqual(mem["state"]["limit_bytes"], 2048)
        self.assertIsNone(mem["image"]["partition_bytes"])
        for partition, reserved in ((None, 1), (4096, -1), (4096, 4096), (64, 65)):
            with self.assertRaisesRegex(ValueError, "partition"):
                compile_st(program, partition_bytes=partition, reserved_bytes=reserved)
        # 953 * 4 B assignments + three NOT instructions, 24 B framing and END.
        full = source("motor := run;" * 952 + "motor := NOT NOT NOT run;")
        image, meta = compile_st(full, partition_bytes=4096, reserved_bytes=256, image_limit=3840)
        self.assertEqual(len(image), 3840)
        self.assertEqual(meta["memory"]["image"]["free_bytes"], 0)
        self.assertEqual(compile_st(full)[0], image)
        with self.assertRaisesRegex(ValueError, "3840 required, target limit 3839.*reserved 257"):
            compile_st(full, partition_bytes=4096, reserved_bytes=257)
        with self.assertRaisesRegex(ValueError, "state bytes: 10 required.*fixed 6, variables 4"):
            compile_st(source("x := 0.5;", "x : REAL;"), state_limit=9)

    def test_value_types(self):
        text = (Path(__file__).resolve().parents[2] / "runtime/tests/values.st").read_text()
        image, info = compile_st(text)
        self.assertEqual(image[5], 15)
        self.assertEqual(info["enums"]["STAGE"], ["IDLE", "BUSY", "DONE"])
        self.assertEqual(info["strings"]["INST.LABELTEXT"]["capacity"], 16)
        self.assertEqual(len(info["strings"]["INST.LABELTEXT"]["words"]), 4)
        self.assertEqual(info["symbols"]["INST.STARTED"][0], "DT")
        self.assertFalse(any(".$DATA" in name for name in info["symbols"]))
        # Enum names and order affect the meaning of retained ordinal values.
        reordered = text.replace("(Idle, Busy, Done)", "(Idle, Done, Busy)")
        self.assertNotEqual(info["memory"]["retain"]["layout_id"],
                            compile_st(reordered)[1]["memory"]["retain"]["layout_id"])
        for wrong, detail in [
                (text.replace("Stage#Busy", "Stage#Missing"), "unknown enum member"),
                (text.replace("Idle, Busy", "Idle, idle"), "invalid enum member"),
                (text.replace("phase := Done", "phase := 1"), "expected STAGE"),
                (text.replace("Stage#Busy", "Busy + 1"), "unsupported operation"),
                (text.replace("STRING[16]", "STRING[3]"), "capacity exceeded"),
                (text.replace("STRING[16]", "STRING[0]"), "length must"),
                (text.replace("2024-02-29", "2023-02-29"), "invalid calendar"),
                (text.replace("12:34:56.789", "24:00:00"), "invalid calendar"),
                (text.replace("12:34:56.789", "12:34:56.7891"), "invalid calendar"),
                (text.replace("= currentTime", "= currentDate"), "expected TOD"),
                (text.replace("Busy:", "Idle:"), "overlapping CASE"),
                (text.replace("1 TO 3", "1 TO 3 BY 0"), "step must"),
                (text.replace("1 TO 3", "32767 TO 32767"), "counter out of range"),
                (text.replace("samples[idx] := idx * 2;", "idx := idx + 1;"), "counter is read-only")]:
            with self.subTest(detail=detail), self.assertRaisesRegex(ValueError, detail):
                compile_st(wrong)
        with self.assertRaisesRegex(ValueError, "capacity exceeded"):
            compile_st(source("msg := '中文';", "msg : STRING[5];"))
        with self.assertRaisesRegex(ValueError, "overlapping CASE"):
            compile_st(source("CASE n OF 1..4: motor := run; 3,5: motor := FALSE; END_CASE;", "n : INT;"))

    def test_wide_types(self):
        image, info = compile_st(source(
            "n := LINT#-9223372036854775808; u := ULINT#18446744073709551615; "
            "bits := LWORD#16#FFFF_FFFF_FFFF_FFFF; r := 4294967296.5; "
            "r := 1.0 + r; n := TRUNC(r); motor := r > 1.0;",
            "n : LINT; u : ULINT; bits : LWORD; r : LREAL;"))
        self.assertEqual(image[5], 15)
        self.assertEqual(info["memory"]["image"]["header_bytes"], 72)
        for bank in ("LI", "ULI", "LW", "LF"):
            self.assertGreaterEqual(info["memory"]["state"]["layout"][bank]["bytes"], 8)
        with self.assertRaisesRegex(ValueError, "instruction version: 15 required"):
            compile_st(source("n := 1;", "n : LINT;"), instruction_limit=14)
        for kind, literal in (("LINT", "9223372036854775808"), ("ULINT", "-1"),
                              ("LWORD", "18446744073709551616"), ("LREAL", "1.5E400")):
            with self.subTest(kind=kind), self.assertRaisesRegex(ValueError, "out of range"):
                compile_st(source(f"x := {kind}#{literal};", f"x : {kind};"))

    def test_compound_types(self):
        text = (Path(__file__).resolve().parents[2] / "runtime/tests/compound.st").read_text()
        image, info = compile_st(text)
        self.assertEqual(image[5], 15)
        self.assertEqual(set(info["array_bounds"].values()), {-1})
        self.assertEqual(len(info["memory"]["retain"]["variables"]), 6)
        for pc in info["array_bounds"]:
            self.assertIn(image[info["memory"]["image"]["header_bytes"] +
                                info["memory"]["image"]["initial_bytes"] + int(pc)], (25, 50))
        for wrong, detail in [
            (text.replace("buffer[pos].valid", "buffer[2].valid"), "invalid field or array index"),
            (text.replace("previous[pos].count", "previous[pos].bad"), "invalid field or array index"),
            (text.replace("[-1..1]", "[1..0]"), "invalid or oversized array range"),
            (text.replace("previous : Samples", "previous : ARRAY [1..3] OF Sample"), "incompatible compound"),
            (text.replace("valid : BOOL;", "count : BOOL;"), "duplicate variable"),
            (text.replace("buffer[pos].valid", "buffer[advance].valid"), "array index requires"),
        ]:
            with self.subTest(detail=detail), self.assertRaisesRegex(ValueError, detail):
                compile_st(wrong)
        # A small fixed-index array is still a legacy program.
        self.assertLess(compile_st(source("motor := a[1];", "a : ARRAY [1..2] OF BOOL;"))[0][5], 15)

    def test_v14_budgets(self):
        for kib in (4, 8, 16, 64):
            size = kib * 1024
            # Account for the header, END and CRC before filling the code area.
            count, extra = divmod(size - (25 if kib == 4 else 73), 4)
            program = source("motor := run;" * (count - 1) + "motor := " + "NOT " * extra + "run;")
            image, meta = compile_st(program, image_limit=size)
            self.assertEqual(len(image), size)
            self.assertEqual(image[5], 1 if kib == 4 else 14)
            self.assertEqual(meta["memory"]["image"]["free_bytes"], 0)
            with self.assertRaisesRegex(ValueError, f"image bytes: {size} required, target limit {size-1}"):
                compile_st(program, image_limit=size - 1)

        decl = " ".join(f"v{i} : DINT;" for i in range(130))
        program = source("v129 := v0;", decl)
        image, meta = compile_st(program, image_limit=4096, state_limit=526)
        self.assertEqual(image[5], 14)
        self.assertEqual(meta["memory"]["state"]["free_bytes"], 0)
        with self.assertRaisesRegex(ValueError, "state bytes: 526 required"):
            compile_st(program, state_limit=525)
        with self.assertRaisesRegex(ValueError, "instruction version: 14 required"):
            compile_st(program, instruction_limit=13)

    def test_limits(self):
        program = source("motor := run;")
        for limit in ("di", "do", "image_limit", "state_limit"):
            with self.subTest(limit=limit), self.assertRaisesRegex(ValueError, "target limit"):
                compile_st(program, **{limit: 0})
        with self.assertRaisesRegex(ValueError, "DI:"):
            compile_st(source("motor := run;", "unused AT %IX0.4 : BOOL;"))

    def test_loops(self):
        text = (Path(__file__).resolve().parents[2] / "runtime/tests/loops.st").read_text()
        image, info = compile_st(text)
        self.assertEqual(image[5], 16)
        self.assertEqual(info["instruction_version"], 16)
        with self.assertRaisesRegex(ValueError, "instruction version: 16 required"):
            compile_st(text, instruction_limit=15)
        for stop, version in [(2, 2), (300, 16)]:
            blob, _ = compile_st(source(f"FOR i := 1 TO {stop} DO motor := run; END_FOR;", "i : INT;"))
            self.assertEqual(blob[5], version)
        for body, detail in [
                ("WHILE run DO motor := run; END_REPEAT;", "unexpected END_REPEAT"),
                ("WHILE 3 DO EXIT; END_WHILE;", "BOOL"),
                ("REPEAT motor := run; UNTIL i END_REPEAT;", "BOOL"),
                ("FOR i := 1 TO n BY 0 DO EXIT; END_FOR;", "step must"),
                ("FOR i := 1 TO n DO i := 2; END_FOR;", "read-only"),
                ("FOR i := 1 TO n DO FOR i := 1 TO 2 DO EXIT; END_FOR; END_FOR;", "counter"),
                ("WHILE run DO " * 9 + "EXIT; " + "END_WHILE; " * 9, "nesting")]:
            with self.subTest(body=body), self.assertRaisesRegex(ValueError, detail):
                compile_st(source(body, "i, n : INT;"))
        for invalid in ("LOOP", "LOOP\nLD I0\nIF\nEND_LOOP", "LD I0\nBREAK_IF",
                        "LOOP\nBREAK_IF\nEND_LOOP", "LOOP\nEND_IF", "LD INT:1\nCHECK_STEP"):
            with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                assemble(invalid + "\nEND")

    def test_budget_origins(self):
        # The first crossing is actionable even if later code increases the total.
        body = "motor := run;\n(* TIZI_LD 12 *) motor := NOT run;\nmotor := run;"
        with self.assertRaisesRegex(ValueError, r"^project.st:8:18 LD #12: image bytes: 38 required, target limit 29"):
            compile_st(source(body), partition_bytes=32, reserved_bytes=3)
        with self.assertRaisesRegex(ValueError, r"^project.st:8:18 LD #12: instruction version: 11 required"):
            compile_st(source("motor := run;\n(* TIZI_LD 12 *) n := n MOD 2;", "n : INT;"), instruction_limit=10)
        with self.assertRaisesRegex(ValueError, r"^project.st:5:5: instruction version: 9 required"):
            compile_st(source("motor := run;", "n : INT := 1;"), instruction_limit=8)
        for limit, label in [({"state_limit": 8}, "state bytes"), ({"instruction_limit": 4}, "instruction version"),
                             ({"image_limit": 27}, "image bytes")]:
            with self.subTest(limit=limit), self.assertRaisesRegex(ValueError, "^project.st:6:5: " + label):
                compile_st(source("motor := run;", "n : INT;\n    x : REAL;"), **limit)
        with self.assertRaisesRegex(ValueError, r"^project.st:8:1: state bytes: 10 required"):
            compile_st(source("motor := run;\nn := 1 + (2 * 3);", "n : INT;"), state_limit=8)
        # The first assignment crossing 4 KiB also promotes the header to v14.
        full = "motor := run;\n" * 1017 + "motor := NOT NOT NOT NOT run;"
        with self.assertRaisesRegex(ValueError, r"^project.st:1024:1: image bytes: 4149"):
            compile_st(source(full), image_limit=4096)
        with self.assertRaisesRegex(ValueError, r"^state bytes: 4 required"):
            compile_st(source("motor := run;"), state_limit=3)
        with self.assertRaisesRegex(ValueError, r"^project.st:7:1: missing END_IF"):
            compile_st(source("IF run THEN\nmotor := run;"))
        with self.assertRaisesRegex(ValueError, r"^project.st:8:1: unsupported ST statement RETURN"):
            compile_st(source("motor := run;\nRETURN;"))

    def test_bistable_allocation(self):
        declarations = " ".join(f"hold{i} : SR;" for i in range(8))
        image, meta = compile_st(source("hold7(S1 := run, R := motor); motor := hold7.Q1;", declarations))
        self.assertEqual(meta["symbols"]["HOLD7.Q1"], ("BOOL", "M7"))
        self.assertEqual(image, assemble(
            "LD Q0\nNOT\nAND M7\nOR I0\nST M7\nLD M7\nST Q0\nEND"))
        self.assertEqual(meta["state_bytes"], 4)

    def test_repeated_trigger(self):
        image, _ = compile_st(source("rise(CLK := run); motor := rise.Q; rise(CLK := motor);",
                                     "rise : R_TRIG;"))
        self.assertEqual(image[5], 3)
        self.assertEqual(image, assemble(
            "LD I0\nR_TRIG E0\nST M0\nLD M0\nST Q0\nLD Q0\nR_TRIG E0\nST M0\nEND"))

    def test_functions(self):
        positional, _ = compile_st(source(
            "a := LIMIT(-5, ABS(SEL(run, -7, MAX(1, 2, MIN(a, 8)))), 20);", "a : DINT;"))
        named, _ = compile_st(source("""
            a := LIMIT(MX := DINT#20, MN := -5, IN := ABS(IN := SEL(
                IN1 := MAX(IN3 := MIN(IN2 := 8, IN1 := a), IN1 := 1, IN2 := 2),
                G := run, IN0 := -7)));
        """, "a : DINT;"))
        self.assertEqual(named, positional)
        self.assertEqual(named[5], 4)
        image, _ = compile_st(source("a := ABS(-a); motor := run;", "a : INT;"))
        self.assertEqual(image, assemble("LD INT:0\nSUB W0\nABS\nST W0\nLD I0\nST Q0\nEND"))
        image, _ = compile_st(source("motor := LIMIT(run, MIN(run, motor), MAX(motor, run));"))
        self.assertEqual(image, assemble(
            "LD Q0\nOR I0\nST M0\nLD I0\nAND Q0\nAND M0\nOR I0\nST Q0\nEND"))
        image, _ = compile_st(source(
            "motor := run; motor := ABS(DINT#-100000) = MAX(50000, DINT#100000);"))
        self.assertEqual(image, assemble(
            "LD I0\nST Q0\nLD DINT:50000\nMAX DINT:100000\nST D0\nLD DINT:-100000\nABS\nEQ D0\nST Q0\nEND"))

    def test_function_diagnostics(self):
        for call, detail in [
            ("SEL(0, a, b)", "BOOL for G"), ("SEL(run, a)", "SEL requires"),
            ("SEL(run, a, b)", "expected INT, got DINT"), ("LIMIT(1, a, T#2ms)", "expected INT"),
            ("ABS(run)", "ABS requires"), ("ABS(T#2ms)", "ABS requires"),
            ("ABS(1, 2)", "ABS requires"), ("MIN()", "at least two"), ("MAX(1)", "at least two"),
            ("MIN(IN1 := 1, IN3 := 2)", "MIN requires"), ("MIN(IN1 := 1, IN1 := 2)", "duplicate"),
            ("LIMIT(0, IN := a, MX := 8)", "cannot mix"), ("MAX(a, INT#40000)", "out of range"),
            ("SQRT(a)", "expected INT"), ("LN(a)", "unsupported function"),
            ("MUX(1)", "1..255"), ("MUX(a, 1, run)", "expected BOOL"),
            ("MUX(run, 1, 2)", "INT or DINT"), ("MUX(T#1ms, 1, 2)", "INT or DINT"),
            ("MUX(-1, a, 2)", "K=-1 outside 0..1"), ("MUX(DINT#2, 1, 2)", "K=2 outside"),
            ("MUX(IN0 := 0, IN2 := 1, K := a)", "MUX requires"),
            ("MUX(a, " + ",".join(["1"] * 256) + ")", "1..255"),
        ]:
            with self.subTest(call=call), self.assertRaisesRegex(ValueError, rf"project.st:\d+:\d+ LD #31.*{detail}"):
                compile_st(source(f"(* TIZI_LD 31 *) a := {call};", "a : INT; b : DINT;"))

    def test_mux(self):
        positional, _ = compile_st(source("a := MUX(k, 10, 20, ABS(a)); motor := MUX(k, TRUE, FALSE, run);",
                                          "k : DINT; a : INT;"))
        named, _ = compile_st(source("""
            a := MUX(IN2 := ABS(a), IN0 := 10, K := k, IN1 := 20);
            motor := MUX(IN2 := run, IN1 := FALSE, IN0 := TRUE, K := k);
        """, "k : DINT; a : INT;"))
        self.assertEqual(named, positional)
        self.assertEqual(positional[5], 5)
        self.assertEqual(positional, assemble(
            "LD W0\nABS\nST W1\nLD D0\nMUX INT:10 INT:20 W1\nST W0\nLD D0\nMUX TRUE FALSE I0\nST Q0\nEND"))

    def test_repeated_blocks(self):
        image, meta = compile_st(source("""
            timer(IN := run, PT := T#1s);
            c(CU := run, R := motor, PV := 2);
            IF run THEN
                timer(IN := run, PT := T#20ms);
                c(CU := motor, R := run, PV := 1);
            END_IF;
        """, "timer : TON; c : CTU;"))
        self.assertEqual(image[5], 5)
        self.assertEqual(meta["presets"], {})
        self.assertEqual(meta["symbols"]["TIMER.PT"], ("TIME", "MS1"))
        self.assertEqual(meta["symbols"]["C.PV"], ("INT", "W0"))
        self.assertEqual(meta["symbols"]["TIMER.ET"], ("TIME", "MS0"))

    def test_real_math(self):
        image, info = compile_st(source("motor := run; x := EXP(COS(IN := SIN(SQRT(x))));", "x : REAL;"))
        self.assertEqual(image, assemble("LD I0\nST Q0\nLD F0\nSQRT\nSIN\nCOS\nEXP\nST F0\nEND"))
        self.assertEqual(image[5], 7)
        self.assertEqual(info["instruction_version"], 7)
        with self.assertRaisesRegex(ValueError, "instruction version: 7 required, target limit 6"):
            compile_st(source("x := SIN(x);", "x : REAL;"), instruction_limit=6)
        self.assertEqual(compile_st(source("x := SIN(x);", "x : REAL;"), instruction_limit=7)[0][5], 7)
        for invalid in (0, 256):
            with self.assertRaisesRegex(ValueError, "instruction limit"):
                compile_st(source("motor := run;"), instruction_limit=invalid)
        self.assertEqual(info["state_bytes"], 10)
        for op in ("SQRT", "SIN", "COS", "EXP"):
            for expr, detail in ((f"{op}(run)", "expected REAL"), (f"{op}(DINT#3)", "expected REAL"),
                                 (f"{op}()", "requires IN"), (f"{op}(x, x)", "requires IN"),
                                 (f"{op}(G := x)", "requires IN")):
                with self.subTest(expr=expr), self.assertRaisesRegex(ValueError, "LD #17.*" + detail):
                    compile_st(source(f"(* TIZI_LD 17 *) x := {expr};", "x : REAL;"))

    def test_real(self):
        image, info = compile_st(source("""
            scaled := DINT_TO_REAL(IN := raw) * REAL#1.25E-2 + bias;
            result := REAL_TO_INT(IN := scaled);
            raw := TRUNC(IN := -scaled);
            motor := ABS(scaled) >= 1;
        """, "bias : REAL := -1.5; scaled : REAL; raw : DINT; result : INT;"))
        self.assertEqual(image[5], 6)
        self.assertEqual(image[20:24], bytes.fromhex("0000c0bf"))
        self.assertEqual(info["symbols"]["SCALED"], ("REAL", "F1"))
        self.assertEqual(info["instructions"][0]["start"], 0)
        self.assertEqual(len(image), info["instructions"][-1]["end"] + 25 + 4 * (image[14] >> 4))
        variables = " ".join(f"v{i} : REAL;" for i in range(8))
        image, _ = compile_st(source("v7 := SEL(run, -1.0, 1.0);", variables))
        self.assertEqual(image[14], 128)
        with self.assertRaisesRegex(ValueError, "state bytes"):
            compile_st(source("v7 := v0;", variables), state_limit=37)
        with self.assertRaisesRegex(ValueError, "image bytes"):
            compile_st(source("v7 := v0;", variables), image_limit=40)

    def test_diagnostics(self):
        for body, decl, detail in [
            ("run := TRUE;", "", "inputs are read-only"),
            ("motor := run;", "alias AT %QX0.0 : BOOL;", "duplicate address"),
            ("motor := run;", "x AT %MW0 : INT;", "unsupported AT"),
            ("motor := run;", "x : WSTRING[256];", "length"),
            ("motor := run;", "x : REAL := 1.0E40;", "out of range"),
            ("x := REAL#-1.0E-50;", "x : REAL;", "out of range"),
            ("x := 0.5 + INT#2;", "x : REAL;", "expected REAL"),
            ("x := REAL_TO_INT(n);", "x : INT; n : DINT;", "expected REAL"),
            ("x := TRUNC(2.5);", "x : REAL;", "integer result"),
            ("motor := run;", " ".join(f"f{i} : REAL;" for i in range(256)), "capacity"),
            ("motor := 2;", "", "expected BOOL"),
            ("cnt := 32768;", "cnt : INT;", "range"),
            ("motor := run;", " ".join(f"b{i} : BOOL;" for i in range(233)), "capacity"),
            ("(* TIZI_LD 17 *) motor := bad;", "", "17.*unknown variable"),
            ("latch(S := run, R := run);", "latch : SR;", "SR requires"),
            ("latch(S := run);", "latch : RS;", "RS requires"),
            ("latch(S1 := run, R := 1);", "latch : SR;", "expected BOOL"),
            ("latch(S := run, R1 := 1);", "latch : RS;", "expected BOOL"),
            ("motor := latch.Q;", "latch : RS;", "unsupported port"),
            ("rise(CLK := 1);", "rise : R_TRIG;", "expected BOOL"),
            ("c(CU := run, R := FALSE, PV := -1);", "c : CTU;", "PV must"),
            ("c(CD := run, LD := TRUE, PV := 32768);", "c : CTD;", "PV must"),
            ("c(CU := run, R := FALSE, PV := n);", "c : CTU; n : INT;", "PV must"),
            ("c(CU := run, CD := run, R := FALSE, PV := 1);", "c : CTUD;", "CTUD requires"),
            ("c(CU := run, R := 1, PV := 2);", "c : CTU;", "expected BOOL"),
            ("EXIT;", "", "EXIT outside loop"),
        ]:
            with self.subTest(body=body, decl=decl), self.assertRaisesRegex(
                    ValueError, rf"project.st:\d+:\d+.*{detail}"):
                compile_st(source(body, decl))
        with self.assertRaisesRegex(ValueError, "period"):
            compile_st(source("motor := run;", period="T#0ms"))
        with self.assertRaisesRegex(ValueError, r"expected \(, got ;"):
            compile_st(source("motor := run;").replace("PROGRAM inst", "TASK other; PROGRAM inst"))


if __name__ == "__main__":
    unittest.main()
