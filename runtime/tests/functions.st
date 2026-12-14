PROGRAM main
VAR
    advance AT %IX0.0 : BOOL;
    pick AT %IX0.1 : BOOL;
    lower AT %IX0.2 : BOOL;
    upper AT %IX0.3 : BOOL;
    active AT %QX0.0 : BOOL;
    clipped AT %QX0.1 : BOOL;
    inRange AT %QX0.2 : BOOL;
    selected AT %QX0.3 : BOOL;
END_VAR
VAR
    sample : INT;
    magnitude : INT;
    peak : INT;
    reversed : INT;
    wide : DINT;
    elapsed : TIME;
END_VAR
sample := LIMIT(-200, sample + SEL(advance, -7, 11), 200);
magnitude := ABS(sample);
peak := MAX(-30, MIN(peak + 1, magnitude, 125), SEL(pick, 5, 15));
reversed := LIMIT(12, sample, -3);
wide := SEL(G := pick, IN0 := -123456, IN1 := 234567);
wide := LIMIT(120000, ABS(wide), 230000);
elapsed := LIMIT(T#10ms, SEL(pick, T#5ms, T#35ms), T#30ms);
active := SEL(advance, lower, upper);
clipped := magnitude > peak;
inRange := MIN(sample, 100) = sample;
selected := SEL(NOT pick, sample < 0, ABS(sample) >= 20);
END_PROGRAM
CONFIGURATION config
RESOURCE resource1 ON PLC
TASK tick(INTERVAL := T#10ms, PRIORITY := 0);
PROGRAM inst WITH tick : main;
END_RESOURCE
END_CONFIGURATION
