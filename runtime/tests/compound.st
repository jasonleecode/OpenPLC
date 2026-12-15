TYPE
    Sample : STRUCT
        valid : BOOL;
        count : LINT := 4294967296;
    END_STRUCT;
    Samples : ARRAY [-1..1] OF Sample;
END_TYPE

FUNCTION_BLOCK UpdateSamples
VAR_IN_OUT data : Samples; END_VAR
VAR_INPUT pos : INT; END_VAR
data[pos].count := data[pos].count + 1;
data[pos].valid := TRUE;
END_FUNCTION_BLOCK

PROGRAM main
VAR RETAIN
    buffer : Samples;
END_VAR
VAR
    advance AT %IX0.0 : BOOL;
    valid AT %QX0.0 : BOOL;
    changed AT %QX0.1 : BOOL;
    previous : Samples;
    pos : INT := -1;
    update : UpdateSamples;
END_VAR
previous := buffer;
update(data := buffer, pos := pos);
valid := buffer[pos].valid;
changed := buffer[pos].count > previous[pos].count;
IF advance THEN
    pos := pos + 1;
    IF pos > 1 THEN
        pos := -1;
    END_IF;
END_IF;
END_PROGRAM
CONFIGURATION config
RESOURCE resource1 ON PLC
TASK tick(INTERVAL := T#10ms, PRIORITY := 0);
PROGRAM inst WITH tick : main;
END_RESOURCE
END_CONFIGURATION
