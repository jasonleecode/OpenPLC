"""IEC value semantics over existing portable scalar storage."""
from dataclasses import replace
from datetime import date
import re

from tizi_ucode import Expr, Statement, COMPARISONS

CALENDAR = {"DATE": "DINT", "TOD": "DINT", "DT": "LINT"}
ALIASES = {"D": "DATE", "TIME_OF_DAY": "TOD", "DATE_AND_TIME": "DT"}
DAY = 86400000
EPOCH = date(1970, 1, 1)
DEFAULTS = {"DATE": "D#1970-01-01", "TOD": "TOD#00:00:00", "DT": "DT#1970-01-01-00:00:00"}


def calendar_value(token):
    kind, _, raw = token.text.partition("#")
    kind = ALIASES.get(kind, kind)
    try:
        days = 0
        if kind != "TOD":
            match = re.fullmatch(r"(\d{4})-(\d{1,2})-(\d{1,2})(?:-(.+))?", raw)
            if not match or (kind == "DATE") != (match[4] is None):
                raise ValueError
            days = (date(int(match[1]), int(match[2]), int(match[3])) - EPOCH).days
            if kind == "DATE":
                return kind, days
            raw = match[4]
        match = re.fullmatch(r"(\d{1,2}):(\d{1,2}):(\d{1,2})(?:\.(\d{1,3}))?", raw)
        if not match:
            raise ValueError
        h, m, s = map(int, match.groups()[:3])
        if h > 23 or m > 59 or s > 59:
            raise ValueError
        ms = int((match[4] or "").ljust(3, "0"))
        return kind, days*DAY + (h*3600 + m*60 + s)*1000 + ms
    except ValueError:
        raise token.error(f"invalid calendar literal {token.text}") from None


def string_bytes(token):
    text = token.text
    if text.startswith('"') and text.endswith('"'):
        out = bytearray()
        i = 1
        while i < len(text)-1:
            c = text[i]
            i += 1
            if c == "$":
                if re.fullmatch("[0-9a-fA-F]{4}", text[i:i+4]):
                    out.extend(bytes.fromhex(text[i:i+4]))
                    i += 4
                    continue
                c = {"N":"\n", "L":"\n", "T":"\t", "R":"\r", "P":"\f", '"':'"', "$":"$"}.get(text[i].upper())
                if c is None:
                    raise token.error("invalid WSTRING escape")
                i += 1
            out.extend(c.encode("utf-16-be"))
        if len(out) > 510:
            raise token.error("WSTRING capacity exceeded")
        return bytes(out)
    if not text.startswith("'") or not text.endswith("'"):
        raise token.error("expected STRING literal")
    escapes = {"N": 10, "L": 10, "R": 13, "T": 9, "P": 12, "'": 39, "$": 36}
    data = bytearray()
    i = 1
    while i < len(text)-1:
        c = text[i]
        i += 1
        if c != "$":
            data.extend(c.encode("utf-8"))
        elif re.fullmatch("[0-9a-fA-F]{2}", text[i:i+2]):
            data.append(int(text[i:i+2], 16))
            i += 2
        elif i < len(text)-1 and text[i].upper() in escapes:
            data.append(escapes[text[i].upper()])
            i += 1
        else:
            raise token.error("invalid STRING escape")
    if len(data) > 255:
        raise token.error("STRING capacity exceeded")
    return bytes(data)


def chunks(data, capacity):
    return [int.from_bytes(data[i:i+4].ljust(4, b"\0"), "big") for i in range(0, capacity, 4)]


class ValueTypes:
    def __init__(self):
        self.enums = {}
        self.kinds = {}
        self.payloads = {}
        self.strings = {}

    def special(self, kind):
        return kind in self.enums or kind in CALENDAR or kind in self.strings

    def string_type(self, capacity, at, base="STRING"):
        if not 1 <= capacity <= 255:
            raise at.error("STRING length must be in 1..255")
        kind = f"{base}[{capacity}]"
        self.strings[kind] = capacity
        return kind

    def default(self, kind):
        if kind in self.enums:
            return kind + "#" + self.enums[kind][0]
        if kind in self.strings:
            return '""' if kind.startswith("W") else "''"
        return DEFAULTS.get(kind, "0")

    def declare(self, linker, key, var, path):
        kind = var.kind
        if var.location:
            raise var.name.error(f"unsupported AT address {var.location} for {kind}")
        self.kinds[key] = kind
        token = replace(var.name, text=var.init or self.default(kind))
        if kind in self.strings:
            capacity = self.strings[kind]
            data = string_bytes(token)
            width = 2 if kind.startswith("W") else 1
            if token.text.startswith('"') != (width == 2):
                raise token.error("incompatible string literal")
            capacity *= width
            if len(data) > capacity:
                raise token.error("STRING capacity exceeded")
            self.payloads[key] = [
                linker.declare(replace(var, kind="UDINT", init=str(n)), f"{path}.$DATA{i}")
                for i, n in enumerate(chunks(data, capacity))]
            return "USINT", str(len(data)//width)
        if kind in self.enums:
            member = token.text.removeprefix(kind + "#")
            if member not in self.enums[kind]:
                raise token.error(f"unknown enum member {token.text}")
            return "INT", str(self.enums[kind].index(member))
        actual, n = calendar_value(token)
        if actual != kind:
            raise token.error(f"expected {kind}, got {actual}")
        return CALENDAR[kind], str(n)

    def literal(self, token):
        word = token.text
        if word.startswith('"'):
            return Expr(token, "WSTRING", string_bytes(token))
        if word.startswith("'"):
            return Expr(token, "STRING", string_bytes(token))
        prefix, sep, member = word.partition("#")
        if sep and ALIASES.get(prefix, prefix) in CALENDAR:
            kind, n = calendar_value(token)
            return Expr(token, kind, f"{CALENDAR[kind]}:{n}")
        if not sep:
            choices = [kind for kind, names in self.enums.items() if word in names]
            if len(choices) > 1:
                raise token.error(f"ambiguous enum member {word}")
            if choices:
                prefix, member = choices[0], word
            else:
                return None
        if prefix in self.enums:
            if member not in self.enums[prefix]:
                raise token.error(f"unknown enum member {word}")
            return Expr(token, prefix, "INT:" + str(self.enums[prefix].index(member)))
        return None

    def lower(self, front):
        """Validate logical types before erasing them to scalar opcodes."""
        def constant(at, kind, n):
            return Expr(at, kind, f"{kind}:{n}")

        operations = ("LEFT", "RIGHT", "MID", "DELETE", "INSERT", "REPLACE", "FIND", "CONCAT")

        def transform(expr, destination=None):
            # Encode validated slot lists. Scratch words need not be adjacent.
            at, op, args = expr.token, expr.op, expr.args
            width = 2 if args[0].kind == "WSTRING" else 1
            n = 2 if op in ("INSERT", "REPLACE", "FIND", "CONCAT") else 1
            if op == "CONCAT" and len(args) > 2:
                return transform(replace(expr, args=(replace(expr, args=args[:-1]), args[-1])), destination)
            payload = bytearray([100, operations.index(op), width])

            def slot(kind, bank, value=None):
                if value is None or value.args or not value.op.startswith(bank) or not value.op[len(bank):].isdigit():
                    name = front.allocate(bank, at, "scratch")
                    if value is not None:
                        token = replace(at, text="$" + name)
                        front.symbols[token.text] = kind, name
                        result.append(Statement(token, "ST", value, name))
                else:
                    name = value.op
                payload.append(int(name[len(bank):]))
                return Expr(at, kind, name)

            sizes = []
            for arg in args[:n]:
                if arg.kind != args[0].kind:
                    raise at.error("incompatible string operands")
                length, words, cap = parts(arg)
                payload.append(cap)
                slot("USINT", "USI", length)
                for word in words:
                    slot("UDINT", "UDI", word)
                sizes.append(cap)
            for arg in args[n:]:
                value = convert(arg)
                if value.kind == "DINT":
                    value = Expr(at, "INT", "DINT_TO_INT", (value,))
                if value.kind not in ("INT", "INTEGER"):
                    raise at.error("expected INT length or position")
                slot("INT", "W", value)
            if op == "FIND":
                output = slot("INT", "W")
            else:
                cap = min(255, sum(sizes))
                if op in ("LEFT", "RIGHT", "MID") and args[1].op.isdigit():
                    cap = min(cap, int(args[1].op))
                if destination is not None:
                    payload.append(self.strings[self.kinds[destination]])
                    payload.append(int(front.symbols[destination][1][3:]))
                    for word in self.payloads[destination]:
                        payload.append(int(front.symbols[word][1][3:]))
                    output = None
                else:
                    payload.append(cap)
                    length = slot("USINT", "USI")
                    words = [slot("UDINT", "UDI") for _ in range((cap*width+3)//4)]
                    output = length, words, cap
            result.append(Statement(at, "TEXT", None, bytes(payload)))
            return output

        def parts(expr):
            at = expr.token
            if expr.kind not in ("STRING", "WSTRING"):
                raise at.error("expected STRING operand")
            width = 2 if expr.kind == "WSTRING" else 1
            if expr.op in operations and (expr.op != "CONCAT" or width == 2 or any(v.args for v in expr.args)):
                return transform(expr)
            if expr.op == "CONCAT":
                if not all(isinstance(arg.op, bytes) for arg in expr.args):
                    return concatenate(expr)
                data = b"".join(arg.op for arg in expr.args)
                if len(data) > 255:
                    raise at.error("STRING capacity exceeded")
                expr = Expr(at, "STRING", data)
            if isinstance(expr.op, bytes):
                data = expr.op
                return (constant(at, "USINT", len(data)//width),
                        [constant(at, "UDINT", n) for n in chunks(data, len(data))], len(data)//width)
            if expr.args or at.text not in self.payloads:
                raise at.error("unsupported STRING expression")
            keys = self.payloads[at.text]
            return (Expr(at, "USINT", expr.op),
                    [Expr(at, "UDINT", front.symbols[key][1]) for key in keys],
                    self.strings[self.kinds[at.text]])

        def concatenate(expr):
            # Pack the right operand after the last live byte of the left one.
            # Each result word overlaps at most two right-hand words.
            at = expr.token
            if len(expr.args) != 2 or any(arg.args for arg in expr.args):
                raise at.error("CONCAT requires two STRING operands")
            na, left, ca = parts(expr.args[0])
            nb, right, cb = parts(expr.args[1])
            if ca + cb > 255:
                raise at.error("STRING capacity exceeded")
            length = Expr(at, "USINT", "ADD", (na, nb))
            n = Expr(at, "INT", "USINT_TO_INT", (na,))
            four = constant(at, "INT", 4)
            index = Expr(at, "INT", "DIV", (n, four))
            shift = Expr(at, "INT", "MUL", (Expr(at, "INT", "MOD", (n, four)), constant(at, "INT", 8)))
            inverse = Expr(at, "INT", "SUB", (constant(at, "INT", 32), shift))
            zero = constant(at, "UDINT", 0)

            def shifted(i, direction, count):
                choices = [right[i-j] if 0 <= i-j < len(right) else zero for j in range(ca//4+1)]
                word = choices[0] if len(choices) == 1 else Expr(at, "UDINT", "MUX", (index, *choices))
                bits = Expr(at, "DWORD", "UDINT_TO_DWORD", (word,))
                return Expr(at, "DWORD", direction, (bits, count))

            data = []
            for i in range((ca+cb+3)//4):
                hi = shifted(i, "SHR", shift)
                lo = shifted(i-1, "SHL", inverse)
                merged = Expr(at, "DWORD", "OR", (hi, lo))
                if i < len(left):
                    prefix = Expr(at, "DWORD", "UDINT_TO_DWORD", (left[i],))
                    merged = Expr(at, "DWORD", "OR", (prefix, merged))
                data.append(Expr(at, "UDINT", "DWORD_TO_UDINT", (merged,)))
            return length, data, ca + cb

        def compare_strings(expr):
            at = expr.token
            length_a, a, _ = parts(expr.args[0])
            length_b, b, _ = parts(expr.args[1])
            zero = constant(at, "UDINT", 0)
            size = max(len(a), len(b))
            a.extend([zero]*(size-len(a)))
            b.extend([zero]*(size-len(b)))
            # Big-endian words retain lexicographic byte order. Length breaks
            # ties when the last bytes are zeros.
            op = expr.op
            result = Expr(at, "BOOL", op, (length_a, length_b))
            for x, y in reversed(list(zip(a, b))):
                same = Expr(at, "BOOL", "EQ", (x, y))
                if op in ("EQ", "NE"):
                    result = Expr(at, "BOOL", "AND" if op == "EQ" else "OR",
                                  (replace(same, op=op), result))
                else:
                    strict = "LT" if op in ("LT", "LE") else "GT"
                    result = Expr(at, "BOOL", "OR", (replace(same, op=strict),
                                  Expr(at, "BOOL", "AND", (same, result))))
            return result

        def convert(expr, expected=None):
            at, op, args = expr.token, expr.op, expr.args
            kind = expr.kind
            if expected != kind and (self.special(expected) or self.special(kind)):
                raise at.error(f"expected {expected or 'scalar'}, got {kind}")
            if op == "FIND":
                return transform(expr)
            if op == "RTC":
                return Expr(at, "LINT", "RTC")
            if op in ("ADD", "SUB") and args[0].kind in ("DATE", "TOD", "DT"):
                a, b = args
                def millis(arg):
                    v = convert(arg, arg.kind)
                    if arg.kind == "DT":
                        return v
                    if arg.kind == "TIME":
                        v = Expr(at, "DINT", "AS_DINT", (v,))
                    x = Expr(at, "LINT", "DINT_TO_LINT", (v,))
                    return Expr(at, "LINT", "MUL", (x, constant(at, "LINT", DAY))) if arg.kind == "DATE" else x
                if b.kind != "TIME" and not (op == "SUB" and a.kind == b.kind):
                    raise at.error("expected TIME offset or matching calendar difference")
                value = Expr(at, "LINT", op, (millis(a), millis(b)))
                if kind == "DT":
                    return value
                day = constant(at, "LINT", DAY)
                if kind in ("DATE", "TOD"):
                    rem = Expr(at, "LINT", "MOD", (value, day))
                    rem = Expr(at, "LINT", "MOD", (Expr(at, "LINT", "ADD", (rem, day)), day))
                    value = rem if kind == "TOD" else Expr(at, "LINT", "DIV", (Expr(at, "LINT", "SUB", (value, rem)), day))
                narrowed = Expr(at, "DINT", "LINT_TO_DINT", (value,))
                return Expr(at, "TIME", "AS_TIME", (narrowed,)) if kind == "TIME" else narrowed
            if op == "LEN":
                length, _, _ = parts(args[0])
                return Expr(at, "INT", "USINT_TO_INT", (length,))
            if op == "CONCAT_DATE_TOD":
                days = Expr(at, "LINT", "DINT_TO_LINT", (convert(args[0], "DATE"),))
                ms = Expr(at, "LINT", "DINT_TO_LINT", (convert(args[1], "TOD"),))
                return Expr(at, "LINT", "ADD", (Expr(at, "LINT", "MUL", (days, constant(at, "LINT", DAY))), ms))
            if op in ("DT_TO_DATE", "DT_TO_TOD"):
                dt = convert(args[0], "DT")
                day = constant(at, "LINT", DAY)
                rem = Expr(at, "LINT", "MOD", (dt, day))
                # Normalize negative remainders for timestamps before the epoch.
                tod = Expr(at, "LINT", "MOD", (Expr(at, "LINT", "ADD", (rem, day)), day))
                value = tod if op == "DT_TO_TOD" else Expr(at, "LINT", "DIV",
                            (Expr(at, "LINT", "SUB", (dt, tod)), day))
                return Expr(at, "DINT", "LINT_TO_DINT", (value,))
            if op in COMPARISONS:
                left, right = args
                if left.kind in ("STRING", "WSTRING") or right.kind in ("STRING", "WSTRING"):
                    if left.kind != right.kind:
                        raise at.error("incompatible string operands")
                    return compare_strings(expr)
                if self.special(left.kind) or self.special(right.kind):
                    return replace(expr, args=(convert(left, left.kind), convert(right, left.kind)))
            if kind in ("STRING", "WSTRING"):
                raise at.error("unsupported STRING expression")
            if self.special(kind):
                if args and op not in ("MUX", "SEL"):
                    raise at.error(f"unsupported operation on {kind}")
                converted = (convert(args[0]), *(convert(v, kind) for v in args[1:])) if args else ()
                return replace(expr, kind=CALENDAR.get(kind, "INT"), args=converted)
            return replace(expr, args=tuple(convert(v) for v in args)) if args else expr

        result = []
        for stmt in front.ir:
            if stmt.value is None:
                result.append(stmt)
                continue
            key = stmt.token.text
            kind = self.kinds.get(key) if stmt.op == "ST" else None
            if kind in self.strings:
                if stmt.value.kind != kind.split("[")[0]:
                    raise stmt.token.error("expected STRING operand of the same type")
                if stmt.value.op in operations and (stmt.value.op != "CONCAT" or kind.startswith("W") or
                        any(a.args or a.token.text == key for a in stmt.value.args)):
                    transform(stmt.value, key)
                    continue
                length, values, capacity = parts(stmt.value)
                if capacity > self.strings[kind]:
                    raise stmt.token.error("STRING capacity exceeded")
                result.append(replace(stmt, value=length))
                for i, name in enumerate(self.payloads[key]):
                    value = values[i] if i < len(values) else constant(stmt.token, "UDINT", 0)
                    result.append(Statement(replace(stmt.token, text=name), "ST", value, front.symbols[name][1]))
            else:
                result.append(replace(stmt, value=convert(stmt.value, kind),
                                      controls=tuple(convert(value) for value in stmt.controls)))
        front.ir = result

    def metadata(self, info, paths):
        symbols = info["symbols"]
        for key in list(symbols):
            if key.startswith("$"):
                del symbols[key]
        for key, kind in self.kinds.items():
            _, addr = symbols[key]
            symbols[key] = (kind.split("[")[0] if kind in self.strings else kind, addr)
            if kind in self.strings:
                info.setdefault("strings", {})[paths[key]] = dict(capacity=self.strings[kind],
                    words=[symbols.pop(part)[1] for part in self.payloads[key]])
        if self.enums:
            info["enums"] = self.enums
        if self.payloads:
            retain = info["memory"]["retain"]
            retain["variables"] = [name for name in retain["variables"] if ".$DATA" not in name]
