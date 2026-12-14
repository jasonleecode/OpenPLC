PROGRAM main
VAR
    bitA AT %IX0.0 : BOOL;
    bitB AT %IX0.1 : BOOL;
    leftInput AT %IX0.2 : BOOL;
    rightInput AT %IX0.3 : BOOL;
    flag AT %QX0.0 : BOOL;
    positive AT %QX0.1 : BOOL;
    large AT %QX0.2 : BOOL;
    delayed AT %QX0.3 : BOOL;
END_VAR
VAR
    channel : INT;
    result : INT;
    wide : DINT;
    elapsed : TIME;
END_VAR
channel := SEL(bitA, 0, 1) + SEL(bitB, 0, 2);
result := MUX(channel, -11, 27, ABS(-100), channel + 30);
wide := MUX(IN3 := -70000, K := channel, IN2 := 100000, IN0 := -90000, IN1 := 80000);
elapsed := MUX(channel, T#10ms, T#20ms, T#30ms, T#40ms);
flag := MUX(channel, FALSE, leftInput, NOT rightInput, TRUE);
positive := result > 0;
large := wide > 90000;
delayed := elapsed >= T#30ms;
END_PROGRAM
CONFIGURATION config
RESOURCE resource1 ON PLC
TASK tick(INTERVAL := T#10ms, PRIORITY := 0);
PROGRAM inst WITH tick : main;
END_RESOURCE
END_CONFIGURATION
