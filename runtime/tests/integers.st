PROGRAM main
VAR
    reduce AT %IX0.0 : BOOL;
    high AT %QX0.0 : BOOL;
    even AT %QX0.1 : BOOL;
END_VAR
VAR RETAIN
    signedValue : SINT := -128;
    smallValue : USINT := 255;
    sampleCount : UINT := 65535;
    wideValue : UDINT := 4294967295;
END_VAR
VAR
    lowPart : UINT;
    signedWide : DINT;
END_VAR
sampleCount := (sampleCount MOD UINT#65535) + UINT#1;
wideValue := wideValue - USINT_TO_UDINT(SEL(reduce, USINT#0, smallValue));
lowPart := UDINT_TO_UINT(wideValue MOD UDINT#65536);
signedWide := SINT_TO_DINT(signedValue);
high := wideValue > UDINT#2147483647;
even := (lowPart MOD UINT#2) = UINT#0;
END_PROGRAM
CONFIGURATION config
RESOURCE resource1 ON PLC
TASK tick(INTERVAL := T#10ms, PRIORITY := 0);
PROGRAM inst WITH tick : main;
END_RESOURCE
END_CONFIGURATION
