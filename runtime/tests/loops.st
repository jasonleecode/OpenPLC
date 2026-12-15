PROGRAM main
VAR
    reverseOrder AT %IX0.0 : BOOL;
    valid AT %QX0.0 : BOOL;
    descending AT %QX0.1 : BOOL;
    first, last, stride, idx, total, hits : INT;
END_VAR
IF reverseOrder THEN
    first := 5; last := 1; stride := -2;
ELSE
    first := 1; last := 5; stride := 2;
END_IF;
total := 0;
FOR idx := first TO last BY stride DO
    hits := 0;
    WHILE hits < idx DO
        hits := hits + 1;
        IF hits = 4 THEN EXIT; END_IF;
        total := total + 1;
    END_WHILE;
END_FOR;
REPEAT
    total := total + 1;
UNTIL total >= 8 END_REPEAT;
valid := total = 8;
descending := idx = -1;
END_PROGRAM
CONFIGURATION config
RESOURCE resource1 ON PLC
TASK tick(INTERVAL := T#10ms, PRIORITY := 0);
PROGRAM inst WITH tick : main;
END_RESOURCE
END_CONFIGURATION
