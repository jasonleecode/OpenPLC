TYPE
    Stage : (Idle, Busy, Done) := Idle;
END_TYPE
PROGRAM main
VAR RETAIN
    phase : Stage;
    labelText : STRING[16] := 'Idle';
    started : DT := DT#1969-12-31-23:59:59.999;
END_VAR
VAR
    active AT %QX0.0 : BOOL;
    valid AT %QX0.1 : BOOL;
    finished AT %QX0.2 : BOOL;
END_VAR
VAR
    samples : ARRAY [1..3] OF INT;
    idx, total : INT;
    currentDate : DATE := DATE#2024-02-29;
    currentTime : TOD := TOD#12:34:56.789;
END_VAR
total := 0;
FOR idx := 1 TO 3 DO
    samples[idx] := idx * 2;
    total := total + samples[idx];
END_FOR;
CASE phase OF
    Idle:
        phase := Stage#Busy;
        labelText := 'Run';
        started := CONCAT_DATE_TOD(currentDate, currentTime);
    Busy:
        phase := Done;
        labelText := 'Done';
    ELSE
        phase := Idle;
        labelText := 'Idle';
END_CASE;
active := phase = Busy AND labelText = 'Run' AND LEN(labelText) = 3;
valid := total = 12 AND idx = 4 AND DT_TO_DATE(started) = currentDate
         AND DT_TO_TOD(started) = currentTime;
finished := phase = Done AND labelText = 'Done';
END_PROGRAM
CONFIGURATION config
RESOURCE resource1 ON PLC
TASK tick(INTERVAL := T#100ms, PRIORITY := 0);
PROGRAM inst WITH tick : main;
END_RESOURCE
END_CONFIGURATION
