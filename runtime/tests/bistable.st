PROGRAM main
VAR
    start AT %IX0.0 : BOOL;
    stop AT %IX0.1 : BOOL;
    firstCall AT %IX0.2 : BOOL;
    secondCall AT %IX0.3 : BOOL;
    setA AT %QX0.0 : BOOL;
    resetA AT %QX0.1 : BOOL;
    riseA AT %QX0.2 : BOOL;
    fallA AT %QX0.3 : BOOL;
    setB AT %QX0.4 : BOOL;
    resetB AT %QX0.5 : BOOL;
    riseB AT %QX0.6 : BOOL;
    fallB AT %QX0.7 : BOOL;
END_VAR
VAR
    setWins : SR;
    resetWins : RS;
    rising : R_TRIG;
    falling : F_TRIG;
END_VAR
IF firstCall THEN
    setWins(S1 := start, R := stop);
    resetWins(S := start, R1 := stop);
    rising(CLK := start);
    falling(CLK := start);
END_IF;
setA := setWins.Q1;
resetA := resetWins.Q1;
riseA := rising.Q;
fallA := falling.Q;
IF secondCall THEN
    setWins(R := start, S1 := stop AND NOT setWins.Q1);
    resetWins(R1 := start AND resetWins.Q1, S := stop);
    rising(CLK := stop);
    falling(CLK := stop);
END_IF;
setB := setWins.Q1;
resetB := resetWins.Q1;
riseB := rising.Q;
fallB := falling.Q;
END_PROGRAM
CONFIGURATION config
RESOURCE resource1 ON PLC
TASK tick(INTERVAL := T#10ms, PRIORITY := 0);
PROGRAM inst WITH tick : main;
END_RESOURCE
END_CONFIGURATION
