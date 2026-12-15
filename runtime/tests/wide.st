PROGRAM main
VAR RETAIN
    signedCount : LINT := -4294967296;
    high : ULINT := ULINT#18446744073709551615;
    pattern : LWORD := LWORD#16#8000_0000_0000_0000;
    precise : LREAL := 4294967296.5;
END_VAR
VAR
    run AT %IX0.0 : BOOL;
    ok AT %QX0.0 : BOOL;
    shifted AT %QX0.1 : BOOL;
    rounded : LINT;
END_VAR
signedCount := signedCount - 1;
high := high - 1;
pattern := ROL(pattern, 1);
precise := precise + LREAL#1.0;
rounded := LREAL_TO_LINT(precise);
ok := (ABS(signedCount) > LINT#4294967296) AND (high > ULINT#9223372036854775807)
      AND (rounded >= LINT#4294967298);
shifted := run AND ((pattern AND LWORD#1) <> LWORD#0);
END_PROGRAM
CONFIGURATION config
RESOURCE resource1 ON PLC
TASK tick(INTERVAL := T#10ms, PRIORITY := 0);
PROGRAM inst WITH tick : main;
END_RESOURCE
END_CONFIGURATION
