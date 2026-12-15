PROGRAM main
VAR
    rawInput AT %IX0.0 : BOOL;
    filtered AT %QX0.0 : BOOL;
    direct AT %QX0.1 : BOOL;
    slowFilter, fastFilter : TZ_DI_FILTER;
END_VAR
slowFilter(IN := rawInput, PT := T#20ms);
fastFilter(IN := rawInput, PT := T#0ms);
filtered := slowFilter.Q;
direct := fastFilter.Q;
END_PROGRAM
CONFIGURATION config
RESOURCE resource1 ON PLC
TASK tick(INTERVAL := T#10ms, PRIORITY := 0);
PROGRAM inst WITH tick : main;
END_RESOURCE
END_CONFIGURATION
