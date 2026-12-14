PROGRAM main
VAR
    up AT %IX0.0 : BOOL;
    down AT %IX0.1 : BOOL;
    clearCount AT %IX0.2 : BOOL;
    loadCount AT %IX0.3 : BOOL;
    enabled AT %IX0.4 : BOOL;
    again AT %IX0.5 : BOOL;
    q0 AT %QX0.0 : BOOL;
    q1 AT %QX0.1 : BOOL;
    q2 AT %QX0.2 : BOOL;
    q3 AT %QX0.3 : BOOL;
    q4 AT %QX0.4 : BOOL;
    q5 AT %QX0.5 : BOOL;
    q6 AT %QX0.6 : BOOL;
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
    onDelay(IN := up, PT := T#30ms);
    offDelay(IN := up, PT := T#30ms);
    pulse(IN := up, PT := T#30ms);
    countUp(CU := up, R := clearCount OR NOT enabled, PV := 3);
    countDown(CD := down, LD := loadCount, PV := 3);
    both(CU := up, CD := down, R := clearCount, LD := loadCount, PV := 3);
END_IF;
IF again THEN
    onDelay(IN := down, PT := T#10ms);
    offDelay(IN := down, PT := T#10ms);
    pulse(IN := down, PT := T#10ms);
    countUp(CU := down, R := clearCount, PV := 1);
    countDown(CD := up, LD := loadCount, PV := 1);
    both(CU := down, CD := up, R := clearCount, LD := loadCount, PV := 1);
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
END_CONFIGURATION
