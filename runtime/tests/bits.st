PROGRAM main
VAR
    flipMask AT %IX0.0 : BOOL;
    chooseLow AT %IX0.1 : BOOL;
    highBit AT %QX0.0 : BOOL;
    matchWord AT %QX0.1 : BOOL;
    maskByte AT %MB0 : BYTE := BYTE#16#A5;
    maskWord AT %MW1 : WORD := WORD#16#FACE;
    flags AT %MD3 : DWORD := DWORD#16#8000_0000;
END_VAR
VAR
    scaleValue : REAL := 1.25;
END_VAR
IF flipMask THEN
    maskByte := NOT maskByte;
    maskWord := maskWord XOR WORD#16#8000;
END_IF;
flags := (flags AND DWORD#16#8000_0000) OR DWORD#16#FF;
flags := flags XOR SEL(chooseLow, DWORD#0, DWORD#16#8000_0000);
highBit := flags > DWORD#16#7FFF_FFFF;
matchWord := (maskWord > WORD#32767) AND (maskByte = BYTE#2#1010_0101);
END_PROGRAM
CONFIGURATION config
RESOURCE resource1 ON PLC
TASK tick(INTERVAL := T#10ms, PRIORITY := 0);
PROGRAM inst WITH tick : main;
END_RESOURCE
END_CONFIGURATION
