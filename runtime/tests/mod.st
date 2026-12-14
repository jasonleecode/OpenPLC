PROGRAM main
VAR
    negative AT %IX0.0 : BOOL;
    reverseSign AT %IX0.1 : BOOL;
    zeroDivisor AT %IX0.2 : BOOL;
    isNegative AT %QX0.0 : BOOL;
    isMultiple AT %QX0.1 : BOOL;
END_VAR
VAR
    dividend : INT;
    divisor : INT;
    remainder : INT;
    wideValue : DINT;
    wideDivisor : DINT;
    wideResult : DINT;
    boundary : DINT;
END_VAR
dividend := dividend + 1;
divisor := SEL(zeroDivisor, SEL(reverseSign, 7, -7), 0);
remainder := SEL(negative, dividend, -dividend) MOD divisor;
wideValue := wideValue + DINT#100003;
wideDivisor := SEL(zeroDivisor, SEL(reverseSign, DINT#65537, DINT#-65537), DINT#0);
wideResult := MOD(IN2 := wideDivisor, IN1 := SEL(negative, wideValue, -wideValue));
boundary := DINT#-2147483648 MOD DINT#-1;
isNegative := remainder < 0;
isMultiple := wideResult = DINT#0;
END_PROGRAM
CONFIGURATION config
RESOURCE resource1 ON PLC
TASK tick(INTERVAL := T#10ms, PRIORITY := 0);
PROGRAM inst WITH tick : main;
END_RESOURCE
END_CONFIGURATION
