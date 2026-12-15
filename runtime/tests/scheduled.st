PROGRAM Sample
VAR_EXTERNAL sharedCount : INT; END_VAR
VAR
    observed AT %QX0.0 : BOOL;
    pulse AT %QX0.1 : BOOL;
    a, b, c, d, e, f, g, h : BOOL;
    old : BOOL := TRUE;
    i0, i1, i2, i3, i4, i5, i6, i7 : INT;
    mirror : INT;
END_VAR
mirror := sharedCount;
observed := mirror MOD 2 = 1;
pulse := old;
old := NOT old;
END_PROGRAM

PROGRAM Increment
VAR_EXTERNAL sharedCount : INT; END_VAR
VAR first, second : Totalizer; END_VAR
first(delta := 2);
second(delta := 1);
sharedCount := first.total - second.total;
END_PROGRAM

FUNCTION_BLOCK Totalizer
VAR_INPUT delta : INT; END_VAR
VAR_OUTPUT total : INT; END_VAR
total := total + delta;
END_FUNCTION_BLOCK

CONFIGURATION config
VAR_GLOBAL sharedCount : INT; END_VAR
RESOURCE resource1 ON PLC
TASK slow(INTERVAL := T#30ms, PRIORITY := 2);
TASK fast(INTERVAL := T#20ms, PRIORITY := 1);
PROGRAM reader WITH slow : Sample;
PROGRAM writer WITH fast : Increment;
END_RESOURCE
END_CONFIGURATION
