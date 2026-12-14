PROGRAM main
VAR
    selectHigh AT %IX0.0 : BOOL;
    highBit AT %QX0.0 : BOOL;
    hasBits AT %QX0.1 : BOOL;
END_VAR
VAR
    amount : INT;
    wide : DINT;
    sampleBits : DWORD;
    leftBits : DWORD;
    rightBits : DWORD;
    rotatedLeft : DWORD;
    rotatedRight : DWORD;
    small : BYTE;
    medium : WORD;
END_VAR
wide := INT_TO_DINT(amount);
sampleBits := SEL(selectHigh, DWORD#16#0123_4567, DWORD#16#89AB_CDEF);
leftBits := SHL(sampleBits, amount);
rightBits := SHR(IN := sampleBits, N := wide);
rotatedLeft := ROL(sampleBits, amount);
rotatedRight := ROR(N := wide, IN := sampleBits);
small := SHL(BYTE#16#81, amount);
medium := ROR(WORD#16#8001, wide);
highBit := rotatedRight >= DWORD#16#8000_0000;
hasBits := (leftBits OR rightBits) <> DWORD#0;
amount := SEL(amount >= 65, amount + 1, 0);
END_PROGRAM
CONFIGURATION config
RESOURCE resource1 ON PLC
TASK tick(INTERVAL := T#10ms, PRIORITY := 0);
PROGRAM inst WITH tick : main;
END_RESOURCE
END_CONFIGURATION
