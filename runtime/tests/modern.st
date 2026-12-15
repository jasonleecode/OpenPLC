PROGRAM Init
VAR_EXTERNAL counter : DINT; END_VAR
counter := 1;
END_PROGRAM

PROGRAM Pulse
VAR_EXTERNAL counter : DINT; END_VAR
counter := counter + 1;
END_PROGRAM

PROGRAM Show
VAR_EXTERNAL counter : DINT; END_VAR
VAR
    inRange AT %QX0.0 : BOOL;
    textOK AT %QX0.1 : BOOL;
    limited : TZ_RANGE;
    label1 : WSTRING[8];
END_VAR
limited(VALUE := counter, LOW := 2, HIGH := 9);
inRange := limited.VALID;
label1 := LEFT("你好PLC", 3);
textOK := FIND(label1, "好") = 2 AND label1 = "你好P";
END_PROGRAM

CONFIGURATION config
VAR_GLOBAL
    fire AT %IX0.0 : BOOL;
    counter : DINT;
END_VAR
RESOURCE inputTask ON PLC
    TASK boot(STARTUP := TRUE, PRIORITY := 1);
    TASK event(SINGLE := fire, PRIORITY := 0);
    PROGRAM init1 WITH boot : Init;
    PROGRAM pulse1 WITH event : Pulse;
END_RESOURCE
RESOURCE displayTask ON PLC
    TASK tick(INTERVAL := T#10ms, PRIORITY := 1);
    PROGRAM display1 WITH tick : Show;
END_RESOURCE
END_CONFIGURATION
