"""Lower ST control flow to structured branches and budgeted loops."""
from dataclasses import replace

from tizi_resource import INTEGERS, SLOT_BYTES, UNSIGNED
from tizi_ucode import BANK, integer_literal

MAX_EXPANSION = 50000
MAX_ITERATIONS = 256


def lower_control(unit, enums):
    from tizi_link import code, internal

    tokens = unit.body
    pos = 0
    active = set()
    exits = []

    def word(offset=0):
        return tokens[pos+offset].text if pos+offset < len(tokens) else "<EOF>"

    def take(expected=None):
        nonlocal pos
        if pos == len(tokens) or expected and word() != expected:
            raise tokens[min(pos, len(tokens)-1)].error(f"expected {expected or 'token'}, got {word()}")
        pos += 1
        return tokens[pos-1]

    def until(delimiter):
        start = pos
        while word() != delimiter:
            take()
        take(delimiter)
        return tokens[start:pos-1]

    def constant(kind):
        sign = take().text if word() in ("-", "+") else ""
        token = take()
        value = token.text
        var = unit.variables.get(value)
        if var and var.modifier == "CONSTANT":
            value = var.init
        if kind in enums:
            member = value.removeprefix(kind + "#")
            if sign or member not in enums[kind]:
                raise token.error(f"unknown enum member {value}")
            return enums[kind].index(member)
        declared = value.partition("#")[0]
        if declared in INTEGERS:
            value = value.partition("#")[2]
        return integer_literal(replace(token, text=sign + value), kind)

    def marker(at, op, expr=()):
        return [replace(at, text="@" + op), *expr, replace(at, text=";")]

    def loop_body(depth, stop):
        exits.append(False)
        body = block(depth + 1, (stop,))
        take(stop)
        return body, exits.pop()

    def block(depth, stops, labels=False):
        if depth > 16:
            raise unit.name.error("control nesting limit exceeded")
        result = []
        while word() not in stops:
            if labels and (word(1) in (":", ",", ".") or word() in ("-", "+") or
                           word().isdigit() or "#" in word()):
                # A field assignment starts with an identifier and a single dot.
                if word(1) != "." or word(2) == ".":
                    break
            at = take()
            if at.text == "FOR":
                result.extend(loop(at, depth))
            elif at.text == "WHILE":
                condition = until("DO")
                result.extend(marker(at, "LOOP"))
                result.extend(marker(at, "BREAK_IF", code(at, "NOT (") + condition + code(at, ")")))
                body, _ = loop_body(depth, "END_WHILE")
                take(";")
                result.extend(body)
                result.extend(marker(at, "END_LOOP"))
            elif at.text == "REPEAT":
                result.extend(marker(at, "LOOP"))
                body, _ = loop_body(depth, "UNTIL")
                result.extend(body)
                test = tokens[pos-1]
                result.extend(marker(test, "BREAK_IF", until("END_REPEAT")))
                take(";")
                result.extend(marker(at, "END_LOOP"))
            elif at.text == "EXIT":
                if not exits:
                    raise at.error("EXIT outside loop")
                exits[-1] = True
                take(";")
                result.extend(marker(at, "BREAK_IF", code(at, "TRUE")))
            elif at.text == "CASE":
                result.extend(selection(at, depth))
            elif at.text == "IF":
                branches = 0
                while True:
                    result.extend([at, *until("THEN"), replace(at, text="THEN")])
                    result.extend(block(depth+1, ("ELSIF", "ELSE", "END_IF")))
                    branches += 1
                    if word() != "ELSIF":
                        break
                    result.append(replace(take(), text="ELSE"))
                    at = replace(tokens[pos-1], text="IF")
                if word() == "ELSE":
                    result.append(take())
                    result.extend(block(depth+1, ("END_IF",)))
                take("END_IF")
                take(";")
                result.extend(code(at, "END_IF;") * branches)
            else:
                if at.text in ("END_FOR", "END_WHILE", "UNTIL", "END_REPEAT", "END_CASE", "ELSE", "END_IF", "ELSIF"):
                    raise at.error(f"unexpected {at.text}")
                if at.text in active and word() == ":=":
                    raise at.error("FOR counter is read-only in loop body")
                result.extend([at, *until(";"), tokens[pos-1]])
            if len(result) > MAX_EXPANSION:
                raise at.error("expanded program too large")
        return result

    def loop(at, depth):
        counter = take()
        name = counter.text
        var = unit.variables.get(name)
        if not var or var.kind not in INTEGERS or name in active or var.modifier == "CONSTANT":
            raise counter.error("FOR requires a writable integer counter")
        take(":=")
        first = until("TO")
        begin = pos
        while word() not in ("BY", "DO"):
            take()
        last = tokens[begin:pos]
        if word() == "BY":
            take()
            stride = until("DO")
        else:
            take("DO")
            stride = code(at, "1")

        def literal(expr):
            if not expr:
                raise at.error("missing FOR expression")
            sign = expr[0].text in ("+", "-")
            if len(expr) != 1 + sign:
                return None
            token = expr[-1]
            item = unit.variables.get(token.text)
            value = item.init if item and item.modifier == "CONSTANT" else token.text
            if value.partition("#")[0] in INTEGERS:
                value = value.partition("#")[2]
            try:
                return integer_literal(replace(token, text=(expr[0].text if sign else "") + value), var.kind)
            except ValueError:
                return None

        start, stop, step = map(literal, (first, last, stride))
        if step == 0:
            raise at.error("FOR step must not be zero")
        active.add(name)
        body, has_exit = loop_body(depth, "END_FOR")
        active.remove(name)
        take(";")
        count = None if None in (start, stop, step) else max(0, (stop-start)//step + 1)
        if count is not None and not has_exit:
            bits = 8*SLOT_BYTES[BANK[var.kind]]
            lo = 0 if var.kind in UNSIGNED else -(1 << (bits-1))
            if any(not lo <= n < lo+(1 << bits) for n in (start, stop, start+step*count)):
                raise at.error("FOR counter out of range")
        if count is None or has_exit or count > MAX_ITERATIONS or count*(len(body)+8) > MAX_EXPANSION:
            # Evaluate bounds and stride once. EXIT skips the increment.
            limit = internal(unit, at, var.kind)
            result = code(at, f"{name} :=") + first + code(at, f"; {limit} :=") + last + code(at, ";")
            if step is None:
                inc = internal(unit, at, var.kind)
                result.extend(code(at, f"{inc} :=") + stride + code(at, ";"))
                result.extend(marker(at, "CHECK_STEP", code(at, f"{inc} <> 0")))
                done = f"(({inc} > 0) AND ({name} > {limit})) OR (({inc} < 0) AND ({name} < {limit}))"
                update = f"+ {inc}"
            else:
                done = f"{name} {'>' if step > 0 else '<'} {limit}"
                update = f"- {-step}" if step < 0 and var.kind in UNSIGNED else f"+ {step}"
            result.extend(marker(at, "LOOP"))
            result.extend(marker(at, "BREAK_IF", code(at, done)))
            result.extend(body)
            result.extend(code(at, f"{name} := {name} {update};"))
            return result + marker(at, "END_LOOP")
        result = code(at, f"{name} := {start};")
        if not count:
            # Check even unreachable statements for type errors.
            return result + code(at, "IF FALSE THEN") + body + code(at, "END_IF;")
        for i in range(count):
            result.extend(body)
            op = "+" if step > 0 else "-"
            result.extend(code(at, f"{name} := {name} {op} {abs(step)};"))
        return result

    def selection(at, depth):
        selector = until("OF")
        # A single saved selector prevents writes in one arm from changing dispatch.
        kinds = [unit.variables[t.text].kind for t in selector if t.text in unit.variables]
        kind = kinds[0] if kinds else "DINT"
        if kind not in INTEGERS and kind not in enums:
            raise at.error("CASE requires an integer or enum selector")
        saved = internal(unit, at, kind)
        matched = internal(unit, at, "BOOL")
        result = code(at, saved + " :=") + selector + code(at, f"; {matched} := FALSE;")
        ranges = []
        while word() not in ("ELSE", "END_CASE"):
            terms = []
            label = tokens[pos] if pos < len(tokens) else at
            while True:
                low = high = constant(kind)
                if word() == ".":
                    take(".")
                    take(".")
                    high = constant(kind)
                if low > high or any(low <= b and high >= a for a, b in ranges):
                    raise label.error("invalid or overlapping CASE labels")
                ranges.append((low, high))
                if len(ranges) > 512:
                    raise at.error("CASE expansion limit exceeded")
                if kind in enums:
                    low, high = (kind + "#" + enums[kind][n] for n in (low, high))
                terms.append(f"({saved} = {low})" if low == high else
                             f"(({saved} >= {low}) AND ({saved} <= {high}))")
                if word() != ",":
                    break
                take()
            take(":")
            result.extend(code(label, "IF " + " OR ".join(terms) + f" THEN {matched} := TRUE;"))
            result.extend(block(depth+1, ("ELSE", "END_CASE"), True))
            result.extend(code(label, "END_IF;"))
            if len(result) > MAX_EXPANSION:
                raise at.error("expanded program too large")
        if not ranges:
            raise at.error("CASE requires at least one label")
        if word() == "ELSE":
            result.extend(code(take(), f"IF NOT {matched} THEN"))
            result.extend(block(depth+1, ("END_CASE",)))
            result.extend(code(at, "END_IF;"))
        take("END_CASE")
        take(";")
        return result

    return block(0, ("<EOF>",))
