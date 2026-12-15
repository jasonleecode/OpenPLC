"""Compile ST through the editor backend and compare each scan with matiec."""
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from tizi_ucode import compile_st


def program(pt, pv):
    outputs = "\n".join(f"q{i} AT %QX0.{i} : BOOL;" for i in range(7))
    return f"""PROGRAM main
VAR
    up AT %IX0.0 : BOOL;
    down AT %IX0.1 : BOOL;
    clearCount AT %IX0.2 : BOOL;
    loadCount AT %IX0.3 : BOOL;
    enabled AT %IX0.4 : BOOL;
    {outputs}
END_VAR
VAR
    onDelay : TON;
    offDelay : TOF;
    pulse : TP;
    countUp : CTU;
    countDown : CTD;
    both : CTUD;
END_VAR
IF enabled THEN
    onDelay(IN := up, PT := T#{pt}ms);
    offDelay(IN := up, PT := T#{pt}ms);
    pulse(IN := up, PT := T#{pt}ms);
    countUp(CU := up, R := clearCount OR NOT enabled, PV := {pv});
    countDown(CD := down, LD := loadCount, PV := {pv});
    both(CU := up, CD := down, R := clearCount, LD := loadCount, PV := {pv});
END_IF;
q0 := onDelay.Q;
q1 := offDelay.Q;
q2 := pulse.Q;
q3 := countUp.Q;
q4 := countDown.Q;
q5 := both.QU;
q6 := both.QD;
END_PROGRAM
CONFIGURATION config
RESOURCE resource1 ON PLC
TASK tick(INTERVAL := T#10ms, PRIORITY := 0);
PROGRAM inst WITH tick : main;
END_RESOURCE
END_CONFIGURATION"""


if __name__ == "__main__":
    for pt, pv in [(0, 0), (1, 1), (25, 2), (30, 32767)]:
        image, _ = compile_st(program(pt, pv), di=8, do=8)
        subprocess.run([sys.argv[1], str(pt), str(pv)], input=image, check=True, timeout=5)
    for name in ("bistable", "functions", "mux", "repeated", "real", "math", "bits", "retain", "shifts", "mod", "integers"):
        source = Path(__file__).with_name(name + ".st").read_text()
        image, _ = compile_st(source, di=8, do=8)
        subprocess.run([sys.argv[1], name], input=image, check=True, timeout=5)
