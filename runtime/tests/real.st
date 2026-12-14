PROGRAM main
VAR
    rise AT %IX0.0 : BOOL;
    pick AT %IX0.1 : BOOL;
    positive AT %QX0.0 : BOOL;
    clipped AT %QX0.1 : BOOL;
END_VAR
VAR
    level : REAL := -2.5;
    scaled : REAL;
    filtered : REAL := REAL#0.1;
    stepSize : INT;
    nearest : INT;
    cut : DINT;
END_VAR
stepSize := SEL(rise, -3, 5);
level := LIMIT(-32.5, level + INT_TO_REAL(stepSize) / 2.0, 32.5);
scaled := MUX(SEL(pick, 0, 1), -level, ABS(level) * REAL#1.25 - 0.5);
filtered := (filtered + scaled) / 3.0;
nearest := REAL_TO_INT(scaled);
cut := TRUNC(scaled);
positive := scaled > 0.0;
clipped := MAX(MIN(level, 20.0), -20.0) <> level;
END_PROGRAM
CONFIGURATION config
RESOURCE resource1 ON PLC
TASK tick(INTERVAL := T#10ms, PRIORITY := 0);
PROGRAM inst WITH tick : main;
END_RESOURCE
END_CONFIGURATION
