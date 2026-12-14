PROGRAM main
VAR
    reverse AT %IX0.0 : BOOL;
    largeAngle AT %IX0.1 : BOOL;
    positive AT %QX0.0 : BOOL;
    aboveOne AT %QX0.1 : BOOL;
END_VAR
VAR
    phase : REAL := -1.0;
    angle : REAL;
    rootVal : REAL;
    sineVal : REAL;
    cosineVal : REAL;
    growth : REAL;
END_VAR
phase := phase + SEL(reverse, 0.125, -0.375);
angle := SEL(largeAngle, phase, phase * 1.0E30);
rootVal := SQRT(ABS(angle));
sineVal := SIN(angle);
cosineVal := COS(IN := angle);
growth := EXP(LIMIT(-104.0, phase, 88.0));
positive := sineVal > 0.0;
aboveOne := growth > 1.0;
END_PROGRAM
CONFIGURATION config
RESOURCE resource1 ON PLC
TASK tick(INTERVAL := T#10ms, PRIORITY := 0);
PROGRAM inst WITH tick : main;
END_RESOURCE
END_CONFIGURATION
