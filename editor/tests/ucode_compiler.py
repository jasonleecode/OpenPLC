"""Regression tests for the editor's single-task UCODE compiler."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
from tizi_ucode import compile_st
from tizi_resource import assemble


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

    def test_limits(self):
        program = source("motor := run;")
        for limit in ("di", "do", "image_limit", "state_limit"):
            with self.subTest(limit=limit), self.assertRaisesRegex(ValueError, "target limit"):
                compile_st(program, **{limit: 0})
        with self.assertRaisesRegex(ValueError, "DI:"):
            compile_st(source("motor := run;", "unused AT %IX0.4 : BOOL;"))

    def test_diagnostics(self):
        for body, decl, detail in [
            ("run := TRUE;", "", "inputs are read-only"),
            ("motor := run;", "alias AT %QX0.0 : BOOL;", "duplicate address"),
            ("motor := run;", "x AT %MW0 : INT;", "unsupported AT"),
            ("motor := run;", "x : REAL;", "unsupported type"),
            ("motor := 2;", "", "expected BOOL"),
            ("cnt := 32768;", "cnt : INT;", "range"),
            ("motor := run;", " ".join(f"b{i} : BOOL;" for i in range(9)), "capacity"),
            ("(* TIZI_LD 17 *) motor := bad;", "", "17.*unknown variable"),
            ("edge(CLK := run); edge(CLK := run);", "edge : R_TRIG;", "duplicate instance"),
            ("WHILE run DO motor := run; END_WHILE;", "", "WHILE"),
        ]:
            with self.subTest(body=body, decl=decl), self.assertRaisesRegex(
                    ValueError, rf"project.st:\d+:\d+.*{detail}"):
                compile_st(source(body, decl))
        with self.assertRaisesRegex(ValueError, "period"):
            compile_st(source("motor := run;", period="T#0ms"))
        with self.assertRaisesRegex(ValueError, "expected PROGRAM"):
            compile_st(source("motor := run;").replace("PROGRAM inst", "TASK other; PROGRAM inst"))


if __name__ == "__main__":
    unittest.main()
