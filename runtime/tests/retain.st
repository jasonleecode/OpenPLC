PROGRAM main
VAR
    enableRun AT %IX0.0 : BOOL;
    motor AT %QX0.0 : BOOL;
END_VAR
VAR RETAIN
    sticky : BOOL;
    total : INT := 7;
    distance : DINT := DINT#-123456;
    delayMs : TIME := T#20ms;
    scaleValue : REAL := 1.25;
    maskByte : BYTE := BYTE#16#A5;
    maskWord : WORD := WORD#16#FACE;
    flags : DWORD := DWORD#16#8000_0000;
END_VAR
VAR NON_RETAIN
    temporary : BOOL := TRUE;
    localCount : INT := -3;
END_VAR
IF enableRun THEN
    sticky := NOT sticky;
    total := total + 1;
    distance := distance + 2;
    delayMs := delayMs + T#10ms;
    scaleValue := scaleValue + 0.5;
    maskByte := NOT maskByte;
    maskWord := maskWord XOR WORD#16#8000;
    flags := flags OR DWORD#16#FF;
END_IF;
temporary := FALSE;
localCount := localCount + 1;
motor := sticky;
END_PROGRAM
CONFIGURATION config
RESOURCE resource1 ON PLC
TASK tick(INTERVAL := T#10ms, PRIORITY := 0);
PROGRAM inst WITH tick : main;
END_RESOURCE
END_CONFIGURATION
