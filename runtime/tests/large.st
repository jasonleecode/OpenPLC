PROGRAM main
VAR RETAIN
    b0, b1, b2, b3, b4, b5, b6, b7, highBit : BOOL;
    n0, n1, n2, n3, n4, n5, n6, n7, total : DINT;
    x0, x1, x2, x3, x4, x5, x6, x7, ratio : REAL;
END_VAR
VAR
    inputBit AT %IX0.0 : BOOL;
    pulse AT %QX0.0 : BOOL;
    done AT %QX0.1 : BOOL;
    active AT %QX0.2 : BOOL;
    timer0, timer1, timer2, timer3, timer4, timer5, timer6, timer7, timer8 : TON;
    c0, c1, c2, c3, c4, c5, c6, c7, c8 : CTU;
    e0, e1, e2, e3, e4, e5, e6, e7, e8 : R_TRIG;
    v00, v01, v02, v03, v04, v05, v06, v07, v08, v09 : DINT;
    v10, v11, v12, v13, v14, v15, v16, v17, v18, v19 : DINT;
    v20, v21, v22, v23, v24, v25, v26, v27, v28, v29 : DINT;
    v30, v31, v32, v33, v34, v35, v36, v37, v38, v39 : DINT;
    v40, v41, v42, v43, v44, v45, v46, v47, v48, v49 : DINT;
    v50, v51, v52, v53, v54, v55, v56, v57, v58, v59 : DINT;
END_VAR
highBit := NOT highBit;
total := total + 1;
v59 := total;
ratio := DINT_TO_REAL(v59);
e8(CLK := inputBit);
timer8(IN := inputBit, PT := T#10ms);
c8(CU := e8.Q, R := FALSE, PV := 2);
pulse := highBit AND (ratio > 0.0);
done := timer8.Q;
active := c8.CV = 2;
END_PROGRAM
CONFIGURATION config
RESOURCE resource1 ON PLC
TASK tick(INTERVAL := T#10ms, PRIORITY := 0);
PROGRAM inst WITH tick : main;
END_RESOURCE
END_CONFIGURATION
