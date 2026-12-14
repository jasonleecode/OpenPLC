#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
EDITOR_DIR="$ROOT_DIR/editor"
QT_ROOT="${QT_ROOT:-$HOME/Qt/6.5.3/gcc_64}"
MATIEC_DIR="$EDITOR_DIR/tools/matiec_linux"
WORK_DIR="${TMPDIR:-/tmp}/tizi-build-pipeline-test"
STGEN_BIN="$WORK_DIR/stgen_cli"

if [[ ! -x "$MATIEC_DIR/iec2iec" || ! -x "$MATIEC_DIR/iec2c" ]]; then
    echo "matiec_linux tools are missing or not executable: $MATIEC_DIR" >&2
    exit 1
fi

"$EDITOR_DIR/tests/verify_matiec_tools.sh" > "$WORK_DIR.matiec.out"
"$EDITOR_DIR/tests/verify_tcp_runtime_server.sh" > "$WORK_DIR.tcp.out"

if [[ ! -d "$QT_ROOT/include/QtCore" || ! -d "$QT_ROOT/include/QtXml" ]]; then
    echo "Qt root not found. Set QT_ROOT to a Qt 6 gcc_64 installation." >&2
    echo "Current QT_ROOT: $QT_ROOT" >&2
    exit 1
fi

rm -rf "$WORK_DIR"
mkdir -p "$WORK_DIR"

c++ -std=gnu++17 -fPIC -pthread \
    -I"$EDITOR_DIR" \
    -isystem "$QT_ROOT/include" \
    -isystem "$QT_ROOT/include/QtCore" \
    -isystem "$QT_ROOT/include/QtXml" \
    -isystem "$QT_ROOT/mkspecs/linux-g++" \
    "$EDITOR_DIR/tests/stgen_cli.cpp" \
    "$EDITOR_DIR/src/core/compiler/StGenerator.cpp" \
    -Wl,-rpath,"$QT_ROOT/lib" \
    "$QT_ROOT/lib/libQt6Core.so.6.5.3" \
    "$QT_ROOT/lib/libQt6Xml.so.6.5.3" \
    -o "$STGEN_BIN"

run_case() {
    local name="$1"
    local project="$2"
    local st_file="$WORK_DIR/$name.st"
    local out_dir="$WORK_DIR/${name}_iec2c"

    "$STGEN_BIN" "$project" > "$st_file"
    "$MATIEC_DIR/iec2iec" -p -i -I "$MATIEC_DIR/lib" "$st_file" > "$WORK_DIR/${name}_iec2iec.out"
    mkdir -p "$out_dir"
    "$MATIEC_DIR/iec2c" -p -i -I "$MATIEC_DIR/lib" -T "$out_dir" "$st_file" > "$WORK_DIR/${name}_iec2c.out"
}

# The Linux template now exports a runtime module. For this compiler smoke
# test, link the module to a one-scan host with no physical I/O or debugger.
cat > "$WORK_DIR/scan_host.c" <<'SCAN_HOST'
#include "tizi_abi.h"
extern const UserLogic_t tizi_user_api;
int tizi_debug(uint8_t op, uint16_t index, uint8_t *buf, uint16_t *size) { return 0; }
void plc_read_inputs(void) {}
void plc_write_outputs(void) {}
static uint32_t now(void) { return 0; }
int main(void) {
    const SystemAPI_t api = { .get_tick_ms = now };
    tizi_user_api.setup(&api);
    tizi_user_api.loop();
    return 0;
}
SCAN_HOST

compile_linux_driver() {
    local name="$1"
    gcc -w \
        -I "$MATIEC_DIR/lib/C" \
        -I "$WORK_DIR/${name}_iec2c" \
        -I "$ROOT_DIR/runtime/include" \
        "$WORK_DIR/scan_host.c" \
        "$EDITOR_DIR/tests/drivers/linux/templates/plc_main.c" \
        "$WORK_DIR/${name}_iec2c/config.c" \
        "$WORK_DIR/${name}_iec2c/resource1.c" \
        -o "$WORK_DIR/${name}_program" \
        -lm
    "$WORK_DIR/${name}_program"
}

run_edge_scan_test() {
    local name="native_ld_edge_scan"
    local test_c="$WORK_DIR/${name}_test.c"
    local test_bin="$WORK_DIR/${name}_test"

    cat > "$test_c" <<'EDGE_TEST_C'
#include "iec_std_lib.h"
#include "POUS.h"
#include <stdio.h>

TIME __CURRENT_TIME;
BOOL __DEBUG = 0;

extern void config_init__(void);
extern void config_run__(unsigned long tick);
extern MAIN RESOURCE1__MAIN_INSTANCE;

static int check_state(const char *label, int yr, int yf) {
    int ok = 1;
    if (RESOURCE1__MAIN_INSTANCE.YR.value != yr) ok = 0;
    if (RESOURCE1__MAIN_INSTANCE.YF.value != yf) ok = 0;
    if (!ok) {
        fprintf(stderr, "%s: expected YR=%d YF=%d, got YR=%u YF=%u\n",
                label, yr, yf,
                RESOURCE1__MAIN_INSTANCE.YR.value,
                RESOURCE1__MAIN_INSTANCE.YF.value);
        return 1;
    }
    return 0;
}

int main(void) {
    int failures = 0;
    config_init__();

    RESOURCE1__MAIN_INSTANCE.B.value = 0;
    config_run__(0);
    failures += check_state("initial low", 0, 0);

    RESOURCE1__MAIN_INSTANCE.B.value = 1;
    config_run__(1);
    failures += check_state("rising pulse", 1, 0);

    RESOURCE1__MAIN_INSTANCE.B.value = 1;
    config_run__(2);
    failures += check_state("held high", 0, 0);

    RESOURCE1__MAIN_INSTANCE.B.value = 0;
    config_run__(3);
    failures += check_state("falling pulse", 0, 1);

    RESOURCE1__MAIN_INSTANCE.B.value = 0;
    config_run__(4);
    failures += check_state("held low", 0, 0);

    return failures == 0 ? 0 : 1;
}
EDGE_TEST_C

    gcc -w \
        -I "$MATIEC_DIR/lib/C" \
        -I "$WORK_DIR/${name}_iec2c" \
        "$test_c" \
        "$WORK_DIR/${name}_iec2c/config.c" \
        "$WORK_DIR/${name}_iec2c/resource1.c" \
        -o "$test_bin" \
        -lm
    "$test_bin"
}

run_plcopen_feedback_test() {
    local name="plcopen_first_steps_linux"
    local test_c="$WORK_DIR/${name}_feedback_test.c"
    local test_bin="$WORK_DIR/${name}_feedback_test"

    cat > "$test_c" <<'FEEDBACK_TEST_C'
#include "iec_std_lib.h"
#include "POUS.h"
#include <stdio.h>

TIME __CURRENT_TIME;
BOOL __DEBUG = 0;

extern void config_init__(void);
extern void config_run__(unsigned long tick);
extern PLC_PRG RESOURCE1__PLC_TASK_INSTANCE;

static int check_counter(const char *label, int expected_fbd, int expected_ld) {
    int fbd = RESOURCE1__PLC_TASK_INSTANCE.CNT2.value;
    int ld = RESOURCE1__PLC_TASK_INSTANCE.CNT5.value;
    if (fbd != expected_fbd || ld != expected_ld) {
        fprintf(stderr, "%s: expected CNT2=%d CNT5=%d, got CNT2=%d CNT5=%d\n",
                label, expected_fbd, expected_ld, fbd, ld);
        return 1;
    }
    return 0;
}

int main(void) {
    int failures = 0;
    config_init__();

    RESOURCE1__PLC_TASK_INSTANCE.RESET.value = 0;
    config_run__(0);
    failures += check_counter("first scan", 1, 1);

    config_run__(1);
    failures += check_counter("second scan", 2, 2);

    RESOURCE1__PLC_TASK_INSTANCE.RESET.value = 1;
    config_run__(2);
    failures += check_counter("reset scan", 17, 17);

    RESOURCE1__PLC_TASK_INSTANCE.RESET.value = 0;
    config_run__(3);
    failures += check_counter("post-reset scan", 18, 18);

    return failures == 0 ? 0 : 1;
}
FEEDBACK_TEST_C

    gcc -w \
        -I "$MATIEC_DIR/lib/C" \
        -I "$WORK_DIR/${name}_iec2c" \
        "$test_c" \
        "$WORK_DIR/${name}_iec2c/config.c" \
        "$WORK_DIR/${name}_iec2c/resource1.c" \
        -o "$test_bin" \
        -lm
    "$test_bin"
}

run_fbd_multi_output_runtime_test() {
    local name="native_fbd_fb_multi_output"
    local test_c="$WORK_DIR/${name}_runtime_test.c"
    local test_bin="$WORK_DIR/${name}_runtime_test"

    cat > "$test_c" <<'MULTI_OUTPUT_TEST_C'
#include "iec_std_lib.h"
#include "POUS.h"
#include <stdio.h>

TIME __CURRENT_TIME;
BOOL __DEBUG = 0;

extern void config_init__(void);
extern void config_run__(unsigned long tick);
extern MAIN RESOURCE1__MAIN_INSTANCE;

static int check_state(const char *label, int expected_count, int expected_done) {
    int count = RESOURCE1__MAIN_INSTANCE.COUNT.value;
    int done = RESOURCE1__MAIN_INSTANCE.DONE.value;
    int mirror = RESOURCE1__MAIN_INSTANCE.DONEMIRROR.value;
    if (count != expected_count || done != expected_done || mirror != expected_done) {
        fprintf(stderr, "%s: expected COUNT=%d DONE=%d DONEMIRROR=%d, got COUNT=%d DONE=%d DONEMIRROR=%d\n",
                label, expected_count, expected_done, expected_done,
                count, done, mirror);
        return 1;
    }
    return 0;
}

static void scan(unsigned long tick, int cu, int reset) {
    RESOURCE1__MAIN_INSTANCE.CU.value = cu;
    RESOURCE1__MAIN_INSTANCE.R.value = reset;
    config_run__(tick);
}

int main(void) {
    int failures = 0;
    config_init__();

    scan(0, 0, 0);
    failures += check_state("initial low", 0, 0);

    for (int pulse = 1; pulse <= 5; ++pulse) {
        scan((unsigned long)(pulse * 2 - 1), 1, 0);
        failures += check_state("rising edge", pulse, pulse >= 5);
        scan((unsigned long)(pulse * 2), 0, 0);
        failures += check_state("falling edge", pulse, pulse >= 5);
    }

    scan(20, 0, 1);
    failures += check_state("reset", 0, 0);

    return failures == 0 ? 0 : 1;
}
MULTI_OUTPUT_TEST_C

    gcc -w \
        -I "$MATIEC_DIR/lib/C" \
        -I "$WORK_DIR/${name}_iec2c" \
        "$test_c" \
        "$WORK_DIR/${name}_iec2c/config.c" \
        "$WORK_DIR/${name}_iec2c/resource1.c" \
        -o "$test_bin" \
        -lm
    "$test_bin"
}

run_case "plcopen_first_steps" "$EDITOR_DIR/tests/first_steps/plc.tizi"
run_case "plcopen_first_steps_linux" "$EDITOR_DIR/tests/first_steps/plcc.tizi"
run_case "plcopen_traffic" "$EDITOR_DIR/tests/first_steps/traffic.tizi"
run_case "plcopen_sfc_multi_actionblock" "$EDITOR_DIR/tests/fixtures/plcopen_sfc_multi_actionblock.tizi"
run_case "native_ld" "$EDITOR_DIR/tests/fixtures/native_ld.tizi"
run_case "native_ld_edge_scan" "$EDITOR_DIR/tests/fixtures/native_ld_edge_scan.tizi"
run_case "native_ld_parallel_reset" "$EDITOR_DIR/tests/fixtures/native_ld_parallel_reset.tizi"
run_case "native_ld_multi_output_negation" "$EDITOR_DIR/tests/fixtures/native_ld_multi_output_negation.tizi"
run_case "native_fbd_block_multi_input" "$EDITOR_DIR/tests/fixtures/native_fbd_block_multi_input.tizi"
run_case "native_fbd_fb_multi_output" "$EDITOR_DIR/tests/fixtures/native_fbd_fb_multi_output.tizi"

grep -q "TIZI_TMP" "$WORK_DIR/native_ld.st"
grep -q "TIZI_EDGE3" "$WORK_DIR/native_ld.st"
grep -q "IF TIZI_TMP" "$WORK_DIR/native_ld.st"

grep -q "TIZI_EDGE2" "$WORK_DIR/native_ld_edge_scan.st"
grep -q "TIZI_EDGE4" "$WORK_DIR/native_ld_edge_scan.st"

grep -q "TIZI_EDGE3" "$WORK_DIR/native_ld_parallel_reset.st"
grep -q " OR " "$WORK_DIR/native_ld_parallel_reset.st"
grep -q "Y := FALSE;" "$WORK_DIR/native_ld_parallel_reset.st"

grep -q "TIZI_TMP1 := A;" "$WORK_DIR/native_ld_multi_output_negation.st"
grep -q "Y1 := TIZI_TMP1;" "$WORK_DIR/native_ld_multi_output_negation.st"
grep -q "Y2 := NOT (TIZI_TMP1);" "$WORK_DIR/native_ld_multi_output_negation.st"
grep -q "B := NOT (TIZI_TMP1);" "$WORK_DIR/native_ld_multi_output_negation.st"
grep -q "Y3 := NOT (NOT (B));" "$WORK_DIR/native_ld_multi_output_negation.st"

grep -q "AND(IN1 := (A) OR (B), IN2 := C)" "$WORK_DIR/native_fbd_block_multi_input.st"
# Functions now materialize a typed result before assigning outputs.
# Shared-output behavior is exercised by editor_graph_semantics.
grep -q "Counter(CU := CU, PV := 5, R := R);" "$WORK_DIR/native_fbd_fb_multi_output.st"
grep -q "Done := Counter.Q;" "$WORK_DIR/native_fbd_fb_multi_output.st"
grep -q "Count := Counter.CV;" "$WORK_DIR/native_fbd_fb_multi_output.st"
grep -q "DoneMirror := Counter.Q;" "$WORK_DIR/native_fbd_fb_multi_output.st"
grep -q "SwitchButton : BOOL;" "$WORK_DIR/plcopen_traffic.st"
grep -q "INITIAL_STEP Standstill" "$WORK_DIR/plcopen_traffic.st"
grep -q "BLINK_ORANGE_LIGHT(N);" "$WORK_DIR/plcopen_traffic.st"
grep -q "STOP_CARS(D, T#2s);" "$WORK_DIR/plcopen_traffic.st"
grep -q "ACTION BLINK_ORANGE_LIGHT:" "$WORK_DIR/plcopen_traffic.st"
grep -q "TON1(IN := NOT (ORANGE_LIGHT), PT := T#500ms);" "$WORK_DIR/plcopen_traffic.st"
grep -q "R_TRIG1(CLK := TON1.Q);" "$WORK_DIR/plcopen_traffic.st"
grep -q ":= NOT (SWITCH_BUTTON);" "$WORK_DIR/plcopen_traffic.st"
awk '
    /TRANSITION .*FROM PEDESTRIAN_RED TO Standstill/ { in_transition=1 }
    in_transition && /:= NOT \(SWITCH_BUTTON\);/ { ok=1 }
    in_transition && /END_TRANSITION/ { exit ok ? 0 : 1 }
    END { exit ok ? 0 : 1 }
' "$WORK_DIR/plcopen_traffic.st"
grep -q "TIZI_SFC_TRANS37 : BOOL;" "$WORK_DIR/plcopen_traffic.st"
grep -q "TIZI_TRANS37_COND(N);" "$WORK_DIR/plcopen_traffic.st"
grep -q "ACTION TIZI_TRANS37_COND:" "$WORK_DIR/plcopen_traffic.st"
grep -q "SR0(R := TON3.Q, S1 := PEDESTRIAN_BUTTON);" "$WORK_DIR/plcopen_traffic.st"
grep -q "TON3(IN := SR0.Q1, PT := T#2s);" "$WORK_DIR/plcopen_traffic.st"
grep -q "TIZI_SFC_TRANS37 := (TON3.Q) OR (WARN_CARS);" "$WORK_DIR/plcopen_traffic.st"
grep -q "Start_act0(N);" "$WORK_DIR/plcopen_sfc_multi_actionblock.st"
grep -q "Start_act1(N);" "$WORK_DIR/plcopen_sfc_multi_actionblock.st"
grep -q "A := TRUE;" "$WORK_DIR/plcopen_sfc_multi_actionblock.st"
grep -q "B := TRUE;" "$WORK_DIR/plcopen_sfc_multi_actionblock.st"

compile_linux_driver "plcopen_traffic"
compile_linux_driver "plcopen_first_steps_linux"
compile_linux_driver "plcopen_sfc_multi_actionblock"
compile_linux_driver "native_ld"
compile_linux_driver "native_ld_edge_scan"
compile_linux_driver "native_ld_parallel_reset"
compile_linux_driver "native_ld_multi_output_negation"
compile_linux_driver "native_fbd_block_multi_input"
compile_linux_driver "native_fbd_fb_multi_output"
run_edge_scan_test
run_plcopen_feedback_test
run_fbd_multi_output_runtime_test

echo "Build pipeline verification passed."
echo "Artifacts: $WORK_DIR"
