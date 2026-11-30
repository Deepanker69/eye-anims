#!/usr/bin/env python3
"""EyeScript: the small game language for EyeBot cloud games.

    python tools/eyescript.py build games/stack.es            -> games/stack.eyg
    python tools/eyescript.py build games/stack.es -o out.eyg
    python tools/eyescript.py run games/stack.es --frames 300 --tap-every 20 --png shot.png
    python tools/eyescript.py disasm games/stack.eyg

This one file holds
  * the compiler       (.es source -> .eyg bytecode file)
  * a reference VM     (must behave exactly like firmware/eye_hub/escript.cpp; tests cross-check both)
  * a screen renderer  (pixel-exact copy of the drawing the board does, for previews and tests)

The language is documented in games/README.md. The file format and opcodes below are the contract with the
firmware: change them only together with escript.cpp and bump FORMAT_VERSION.
"""
import math
import os
import struct
import sys
import zlib

# ---------------------------------------------------------------- format contract (keep in sync with escript.h)
MAGIC = b"EYG1"
FORMAT_VERSION = 1
HEADER_SIZE = 40
TITLE_LEN = 16
MAX_FILE = 32 * 1024
MAX_CODE = 24 * 1024
MAX_GLOBALS = 1024
MAX_ARRAYS = 64
MAX_ARRAY_CELLS = 4096
MAX_FUNCS = 256
MAX_STRINGS = 256
MAX_STRING_LEN = 64
MAX_SPRITES = 64
MAX_PARAMS = 15
STACK_SIZE = 256
CALL_DEPTH = 32
BUDGET = 200000          # instructions per init/update call
NO_FUNC = 0xFFFF

OPS = [  # (name, operand bytes)
    ("PUSH8", 1), ("PUSH16", 2), ("PUSH32", 4), ("POP", 0), ("DUP", 0),
    ("LDG", 2), ("STG", 2), ("LDL", 1), ("STL", 1), ("LDA", 2), ("STA", 2),
    ("ADD", 0), ("SUB", 0), ("MUL", 0), ("DIV", 0), ("MOD", 0),
    ("AND", 0), ("OR", 0), ("XOR", 0), ("SHL", 0), ("SHR", 0),
    ("NEG", 0), ("NOT", 0), ("BNOT", 0), ("BOOL", 0),
    ("EQ", 0), ("NE", 0), ("LT", 0), ("LE", 0), ("GT", 0), ("GE", 0),
    ("JMP", 2), ("JZ", 2), ("JNZ", 2), ("CALL", 2), ("RET", 0), ("NCALL", 2),
]
OP = {name: i for i, (name, _) in enumerate(OPS)}
OPLEN = [n for _, n in OPS]

# id = position. (name, argument count). Host-side natives draw / read input; the rest live in the VM.
NATIVES = [
    ("cls", 0), ("pixel", 3), ("line", 5), ("rect", 5), ("frect", 5), ("circle", 4), ("fcircle", 4),
    ("tri", 7), ("ftri", 7), ("text", 4), ("num", 4), ("ctext", 3), ("draw", 4), ("getpx", 2),
    ("tap", 0), ("down", 0), ("ms", 0), ("frame", 0), ("rnd", 2), ("seed", 1), ("sin", 1), ("cos", 1),
    ("abs", 1), ("min", 2), ("max", 2), ("clamp", 3), ("sqrt", 1), ("hit", 8), ("gameover", 1),
    ("best", 0), ("print", 1),
]
NATIVE = {name: (i, argc) for i, (name, argc) in enumerate(NATIVES)}

ERR_NAMES = {0: "ok", 1: "bad file", 2: "bad code", 3: "stack overflow", 4: "stack underflow",
             5: "calls too deep", 6: "array index out of range", 7: "division by zero",
             8: "too slow (infinite loop?)", 9: "out of memory"}
E_BAD_FILE, E_BAD_CODE, E_STACK_OVER, E_STACK_UNDER, E_CALL_DEPTH, E_INDEX, E_DIV_ZERO, E_BUDGET, E_NO_MEMORY = range(1, 10)

SIN_TABLE = [int(math.floor(math.sin(math.radians(d)) * 1024 + 0.5)) for d in range(91)]


# ---------------------------------------------------------------- int32 arithmetic (same results as the C VM)
def i32(v):
    v &= 0xFFFFFFFF
    return v - 0x100000000 if v & 0x80000000 else v


def idiv(a, b):  # C truncating division, INT_MIN / -1 wraps
    q = abs(a) // abs(b)
    return i32(q if (a < 0) == (b < 0) else -q)


def imod(a, b):
    return i32(a - b * idiv(a, b))


def isin(deg):
    d = int(math.fmod(deg, 360))  # C % semantics
    if d < 0:
        d += 360
    if d <= 90:
        return SIN_TABLE[d]
    if d <= 180:
        return SIN_TABLE[180 - d]
    if d <= 270:
        return -SIN_TABLE[d - 180]
    return -SIN_TABLE[360 - d]


def icos(deg):
    return isin(int(math.fmod(deg, 360)) + 90)


# ---------------------------------------------------------------- compiler
class CompileError(Exception):
    def __init__(self, msg, line):
        super().__init__(f"line {line}: {msg}")
        self.line = line


KEYWORDS = {"const", "var", "fn", "if", "else", "while", "for", "break", "continue", "return", "sprite",
            "true", "false", "title", "fps"}
OPERATORS = ["<<=", ">>=", "==", "!=", "<=", ">=", "<<", ">>", "&&", "||", "+=", "-=", "*=", "/=", "%=",
             "&=", "|=", "^=", "++", "--", "+", "-", "*", "/", "%", "&", "|", "^", "!", "~", "<", ">",
             "=", "(", ")", "{", "}", "[", "]", ",", ";"]


class Tok:
    __slots__ = ("kind", "val", "line")

    def __init__(self, kind, val, line):
        self.kind, self.val, self.line = kind, val, line

    def __repr__(self):
        return f"{self.kind}:{self.val!r}@{self.line}"


def lex(src):
    toks, i, line, n = [], 0, 1, len(src)
    while i < n:
        c = src[i]
        if c == "\n":
            line += 1
            i += 1
        elif c in " \t\r":
            i += 1
        elif src.startswith("//", i):
            while i < n and src[i] != "\n":
                i += 1
        elif src.startswith("/*", i):
            j = src.find("*/", i + 2)
            if j < 0:
                raise CompileError("unclosed /* comment", line)
            line += src.count("\n", i, j)
            i = j + 2
        elif c.isdigit():
            j = i
            if src.startswith(("0x", "0X"), i):
                j += 2
                while j < n and src[j] in "0123456789abcdefABCDEF_":
                    j += 1
                text = src[i + 2:j].replace("_", "")
                if not text:
                    raise CompileError("bad hex number", line)
                v = int(text, 16)
            else:
                while j < n and (src[j].isdigit() or src[j] == "_"):
                    j += 1
                v = int(src[i:j].replace("_", ""))
            if j < n and (src[j].isalnum() or src[j] == "_"):
                raise CompileError(f"bad number '{src[i:j + 1]}'", line)
            if v > 0xFFFFFFFF:
                raise CompileError("number too big (32-bit)", line)
            toks.append(Tok("num", i32(v) if v > 0x7FFFFFFF else v, line))
            i = j
        elif c.isalpha() or c == "_":
            j = i
            while j < n and (src[j].isalnum() or src[j] == "_"):
                j += 1
            w = src[i:j]
            toks.append(Tok("kw" if w in KEYWORDS else "name", w, line))
            i = j
        elif c == '"':
            j, out = i + 1, []
            while True:
                if j >= n or src[j] == "\n":
                    raise CompileError("unclosed string", line)
                if src[j] == '"':
                    break
                if src[j] == "\\" and j + 1 < n and src[j + 1] in '"\\':
                    out.append(src[j + 1])
                    j += 2
                    continue
                if not (32 <= ord(src[j]) <= 126):
                    raise CompileError("strings may only use plain ASCII characters", line)
                out.append(src[j])
                j += 1
            toks.append(Tok("str", "".join(out), line))
            i = j + 1
        else:
            for op in OPERATORS:
                if src.startswith(op, i):
                    toks.append(Tok("op", op, line))
                    i += len(op)
                    break
            else:
                raise CompileError(f"unexpected character '{c}'", line)
    toks.append(Tok("eof", None, line))
    return toks


BINARY_LEVELS = [["||"], ["&&"], ["|"], ["^"], ["&"], ["==", "!="], ["<", "<=", ">", ">="], ["<<", ">>"],
                 ["+", "-"], ["*", "/", "%"]]
BIN_OP = {"|": "OR", "^": "XOR", "&": "AND", "==": "EQ", "!=": "NE", "<": "LT", "<=": "LE", ">": "GT",
          ">=": "GE", "<<": "SHL", ">>": "SHR", "+": "ADD", "-": "SUB", "*": "MUL", "/": "DIV", "%": "MOD"}


def eval_bin(op, a, b, line):
    if op == "+": return i32(a + b)
    if op == "-": return i32(a - b)
    if op == "*": return i32(a * b)
    if op in ("/", "%"):
        if b == 0:
            raise CompileError("division by zero", line)
        return idiv(a, b) if op == "/" else imod(a, b)
    if op == "&": return i32(a & b)
    if op == "|": return i32(a | b)
    if op == "^": return i32(a ^ b)
    if op == "<<": return i32((a & 0xFFFFFFFF) << (b & 31))
    if op == ">>": return a >> (b & 31)
    if op == "==": return int(a == b)
    if op == "!=": return int(a != b)
    if op == "<": return int(a < b)
    if op == "<=": return int(a <= b)
    if op == ">": return int(a > b)
    if op == ">=": return int(a >= b)
    if op == "&&": return int(bool(a) and bool(b))
    if op == "||": return int(bool(a) or bool(b))
    raise AssertionError(op)


class Func:
    def __init__(self, name, params, line):
        self.name, self.params, self.line = name, params, line
        self.code = bytearray()
        self.relocs = []          # offsets of u16 jump targets (relative to function start)
        self.nlocals = len(params)
        self.defined = False


class Compiler:
    def __init__(self, src, name="game"):
        self.toks = lex(src)
        self.p = 0
        self.name = name
        self.title = None
        self.fps = 30
        self.consts = {}
        self.globals = {}        # name -> index
        self.arrays = {}         # name -> (index, length)
        self.array_lens = []
        self.sprites = {}        # name -> index
        self.sprite_data = []    # (w, h, bytes)
        self.strings = []
        self.string_ids = {}
        self.funcs = {}          # name -> Func
        self.order = []          # function order in the file
        self.ginit = Func("__start", [], 0)
        self.cur = None
        self.scopes = []
        self.loops = []          # (continue_label_patches, break_patches, continue_target or None)
        self._prescan()

    # ---------- token helpers
    def peek(self, k=0):
        return self.toks[self.p + k]

    def next(self):
        t = self.toks[self.p]
        self.p += 1
        return t

    def at(self, kind, val=None, k=0):
        t = self.peek(k)
        return t.kind == kind and (val is None or t.val == val)

    def accept(self, kind, val=None):
        if self.at(kind, val):
            return self.next()
        return None

    def expect(self, kind, val=None, what=None):
        t = self.peek()
        if not self.at(kind, val):
            want = what or (repr(val) if val else kind)
            got = "end of file" if t.kind == "eof" else repr(t.val)
            raise CompileError(f"expected {want}, found {got}", t.line)
        return self.next()

    def expect_name(self, what="a name"):
        return self.expect("name", what=what)

    # ---------- declarations
    def _prescan(self):
        """Learn every function's name and parameters first, so functions can call each other in any order."""
        t = self.toks
        for i in range(len(t) - 2):
            if t[i].kind == "kw" and t[i].val == "fn":
                nm = t[i + 1]
                if nm.kind != "name":
                    raise CompileError("expected a function name after fn", t[i].line)
                if nm.val in self.funcs:
                    raise CompileError(f"function '{nm.val}' defined twice", nm.line)
                if nm.val in NATIVE or nm.val == "len":
                    raise CompileError(f"'{nm.val}' is a built-in function name", nm.line)
                j, params = i + 3, []
                if t[i + 2].kind != "op" or t[i + 2].val != "(":
                    raise CompileError("expected ( after the function name", nm.line)
                while not (t[j].kind == "op" and t[j].val == ")"):
                    if t[j].kind != "name":
                        raise CompileError("expected a parameter name", t[j].line)
                    if t[j].val in params:
                        raise CompileError(f"parameter '{t[j].val}' used twice", t[j].line)
                    params.append(t[j].val)
                    j += 1
                    if t[j].kind == "op" and t[j].val == ",":
                        j += 1
                if len(params) > MAX_PARAMS:
                    raise CompileError(f"too many parameters (max {MAX_PARAMS})", nm.line)
                self.funcs[nm.val] = Func(nm.val, params, nm.line)

    def check_new_global(self, tok):
        n = tok.val
        if n in self.consts or n in self.globals or n in self.arrays or n in self.sprites:
            raise CompileError(f"'{n}' is already defined", tok.line)
        if n in self.funcs or n in NATIVE or n == "len":
            raise CompileError(f"'{n}' is a function name", tok.line)

    def const_expr(self, what="a constant"):
        line = self.peek().line
        e = self.fold(self.expr())
        if e[0] != "num":
            raise CompileError(f"{what} must be a constant number", line)
        return e[1]

    def compile(self):
        while not self.at("eof"):
            t = self.peek()
            if self.accept("kw", "const"):
                while True:
                    nm = self.expect_name()
                    self.check_new_global(nm)
                    self.expect("op", "=")
                    self.consts[nm.val] = self.const_expr()
                    if not self.accept("op", ","):
                        break
                self.expect("op", ";")
            elif self.accept("kw", "var"):
                self.global_var()
            elif self.accept("kw", "sprite"):
                self.sprite_decl()
            elif self.accept("kw", "fn"):
                self.function()
            elif self.accept("kw", "title"):
                s = self.expect("str", what="a title string")
                if not s.val or len(s.val) > TITLE_LEN:
                    raise CompileError(f"title must be 1-{TITLE_LEN} characters", s.line)
                self.title = s.val
                self.expect("op", ";")
            elif self.accept("kw", "fps"):
                v = self.const_expr("fps")
                if not 1 <= v <= 60:
                    raise CompileError("fps must be 1-60", t.line)
                self.fps = v
                self.expect("op", ";")
            else:
                raise CompileError(f"unexpected {t.val!r} at top level (expected const, var, sprite, fn, title or fps)", t.line)
        return self.link()

    def global_var(self):
        while True:
            nm = self.expect_name()
            self.check_new_global(nm)
            if self.accept("op", "["):
                ln = self.const_expr("array size")
                self.expect("op", "]")
                if not 1 <= ln <= MAX_ARRAY_CELLS:
                    raise CompileError(f"array size must be 1-{MAX_ARRAY_CELLS}", nm.line)
                if len(self.arrays) >= MAX_ARRAYS:
                    raise CompileError(f"too many arrays (max {MAX_ARRAYS})", nm.line)
                if sum(self.array_lens) + ln > MAX_ARRAY_CELLS:
                    raise CompileError(f"arrays use more than {MAX_ARRAY_CELLS} cells in total", nm.line)
                idx = len(self.array_lens)
                self.arrays[nm.val] = (idx, ln)
                self.array_lens.append(ln)
                if self.accept("op", "="):
                    self.expect("op", "{")
                    vals = []
                    if not self.at("op", "}"):
                        while True:
                            vals.append(self.const_expr("array value"))
                            if not self.accept("op", ","):
                                break
                    self.expect("op", "}")
                    if len(vals) > ln:
                        raise CompileError(f"{len(vals)} values for an array of {ln}", nm.line)
                    self.cur = self.ginit
                    for k, v in enumerate(vals):
                        if v:
                            self.emit_push(k)
                            self.emit_push(v)
                            self.emit("STA", idx, 2)
                    self.cur = None
            else:
                if len(self.globals) >= MAX_GLOBALS:
                    raise CompileError(f"too many variables (max {MAX_GLOBALS})", nm.line)
                idx = len(self.globals)
                self.globals[nm.val] = idx
                if self.accept("op", "="):
                    self.cur = self.ginit
                    self.scopes = []
                    self.gen(self.fold(self.expr()))
                    self.emit("STG", idx, 2)
                    self.cur = None
            if not self.accept("op", ","):
                break
        self.expect("op", ";")

    def sprite_decl(self):
        nm = self.expect_name()
        self.check_new_global(nm)
        self.expect("op", "(")
        w = self.const_expr("sprite width")
        self.expect("op", ",")
        h = self.const_expr("sprite height")
        self.expect("op", ")")
        self.expect("op", "=")
        if not (1 <= w <= 128 and 1 <= h <= 64):
            raise CompileError("sprite size must be 1-128 x 1-64", nm.line)
        parts = [self.expect("str", what="sprite pixels").val]
        while self.at("str"):
            parts.append(self.next().val)
        self.expect("op", ";")
        text = "".join(parts)
        bw = (w + 7) // 8
        data = bytearray(bw * h)
        if text and set(text) <= set("#.X_ "):
            pix = text.replace(" ", "")
            if len(pix) != w * h:
                raise CompileError(f"sprite needs {w * h} pixels ('#' or '.'), got {len(pix)}", nm.line)
            for y in range(h):
                for x in range(w):
                    if pix[y * w + x] in "#X":
                        data[y * bw + x // 8] |= 0x80 >> (x & 7)
        else:
            hx = text.replace(" ", "")
            try:
                raw = bytes.fromhex(hx)
            except ValueError:
                raise CompileError("sprite must be '#'/'.' pixels or hex bytes", nm.line)
            if len(raw) != len(data):
                raise CompileError(f"sprite needs {len(data)} hex bytes, got {len(raw)}", nm.line)
            data[:] = raw
        if len(self.sprite_data) >= MAX_SPRITES:
            raise CompileError(f"too many sprites (max {MAX_SPRITES})", nm.line)
        self.sprites[nm.val] = len(self.sprite_data)
        self.sprite_data.append((w, h, bytes(data)))

    def function(self):
        nm = self.expect_name()
        f = self.funcs[nm.val]
        if nm.val in ("init", "update") and f.params:
            raise CompileError(f"{nm.val}() takes no parameters", nm.line)
        self.expect("op", "(")
        while not self.accept("op", ")"):
            self.next()
        self.cur = f
        self.scopes = [{p: i for i, p in enumerate(f.params)}]
        self.block()
        self.emit_push(0)
        self.emit("RET")
        f.defined = True
        self.order.append(f)
        self.cur = None
        self.scopes = []

    # ---------- statements
    def block(self):
        self.expect("op", "{")
        self.scopes.append({})
        while not self.accept("op", "}"):
            if self.at("eof"):
                raise CompileError("missing }", self.peek().line)
            self.statement()
        self.scopes.pop()

    def body(self):
        if self.at("op", "{"):
            self.block()
        else:
            self.scopes.append({})
            self.statement()
            self.scopes.pop()

    def statement(self):
        t = self.peek()
        if self.accept("kw", "var"):
            while True:
                nm = self.expect_name()
                if nm.val in self.scopes[-1]:
                    raise CompileError(f"'{nm.val}' is already defined here", nm.line)
                if self.at("op", "["):
                    raise CompileError("arrays must be global (declare them outside functions)", nm.line)
                slot = self.cur.nlocals
                if slot >= 255:
                    raise CompileError("too many local variables", nm.line)
                self.cur.nlocals += 1
                if self.accept("op", "="):
                    self.gen(self.fold(self.expr()))
                else:
                    self.emit_push(0)
                self.emit("STL", slot, 1)
                self.scopes[-1][nm.val] = slot   # visible only after its own initializer
                if not self.accept("op", ","):
                    break
            self.expect("op", ";")
        elif self.accept("kw", "if"):
            self.expect("op", "(")
            cond = self.fold(self.expr())
            self.expect("op", ")")
            self.gen(cond)
            jz = self.emit_jump("JZ")
            self.body()
            if self.accept("kw", "else"):
                jend = self.emit_jump("JMP")
                self.patch(jz)
                self.body()
                self.patch(jend)
            else:
                self.patch(jz)
        elif self.accept("kw", "while"):
            self.expect("op", "(")
            top = len(self.cur.code)
            cond = self.fold(self.expr())
            self.expect("op", ")")
            self.gen(cond)
            jz = self.emit_jump("JZ")
            self.loops.append(([], [], top))
            self.body()
            _, breaks, _ = self.loops.pop()
            self.emit_jump("JMP", top)
            self.patch(jz)
            for b in breaks:
                self.patch(b)
        elif self.accept("kw", "for"):
            self.expect("op", "(")
            self.scopes.append({})
            if not self.at("op", ";"):
                if self.at("kw", "var"):
                    self.statement()        # consumes its own ';'
                else:
                    self.simple()
                    self.expect("op", ";")
            else:
                self.expect("op", ";")
            top = len(self.cur.code)
            jz = None
            if not self.at("op", ";"):
                self.gen(self.fold(self.expr()))
                jz = self.emit_jump("JZ")
            self.expect("op", ";")
            # the step is compiled after the body: remember its tokens
            step_start = self.p
            depth = 0
            while not (depth == 0 and self.at("op", ")")):
                if self.at("eof"):
                    raise CompileError("missing ) in for", t.line)
                if self.at("op", "("):
                    depth += 1
                if self.at("op", ")"):
                    depth -= 1
                self.next()
            step_end = self.p
            self.expect("op", ")")
            self.loops.append(([], [], None))
            self.body()
            conts, breaks, _ = self.loops.pop()
            for c in conts:
                self.patch(c)
            if step_end > step_start:
                save = self.p
                self.p = step_start
                self.simple()
                if self.p != step_end:
                    raise CompileError("bad step in for(...)", self.peek().line)
                self.p = save
            self.emit_jump("JMP", top)
            if jz is not None:
                self.patch(jz)
            for b in breaks:
                self.patch(b)
            self.scopes.pop()
        elif self.accept("kw", "break"):
            if not self.loops:
                raise CompileError("break outside a loop", t.line)
            self.loops[-1][1].append(self.emit_jump("JMP"))
            self.expect("op", ";")
        elif self.accept("kw", "continue"):
            if not self.loops:
                raise CompileError("continue outside a loop", t.line)
            conts, _, target = self.loops[-1]
            if target is not None:
                self.emit_jump("JMP", target)
            else:
                conts.append(self.emit_jump("JMP"))
            self.expect("op", ";")
        elif self.accept("kw", "return"):
            if self.at("op", ";"):
                self.emit_push(0)
            else:
                self.gen(self.fold(self.expr()))
            self.emit("RET")
            self.expect("op", ";")
        elif self.at("op", "{"):
            self.block()
        elif self.accept("op", ";"):
            pass
        else:
            self.simple()
            self.expect("op", ";")

    def simple(self):
        """assignment, ++/--, or a call whose value is dropped"""
        t = self.peek()
        if t.kind != "name":
            raise CompileError(f"expected a statement, found {t.val!r}", t.line)
        if self.at("op", "(", 1):
            e = self.fold(self.expr())
            self.gen(e)
            self.emit("POP")
            return
        nm = self.next()
        index = None
        if self.accept("op", "["):
            index = self.fold(self.expr())
            self.expect("op", "]")
        op = self.peek()
        if op.kind != "op" or op.val not in ("=", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<=", ">>=", "++", "--"):
            raise CompileError(f"expected =, +=, ++ ... after '{nm.val}'", op.line)
        self.next()
        if op.val in ("++", "--"):
            rhs, binop = ("num", 1), ("+" if op.val == "++" else "-")
        elif op.val == "=":
            rhs, binop = self.fold(self.expr()), None
        else:
            rhs, binop = self.fold(self.expr()), op.val[:-1]
        if index is None:
            kind, slot = self.lookup_var(nm)
            if binop:
                self.emit("LDL" if kind == "local" else "LDG", slot, 1 if kind == "local" else 2)
                self.gen(rhs)
                self.emit(BIN_OP[binop])
            else:
                self.gen(rhs)
            self.emit("STL" if kind == "local" else "STG", slot, 1 if kind == "local" else 2)
        else:
            aidx = self.lookup_array(nm)
            self.gen(index)
            if binop:
                self.emit("DUP")
                self.emit("LDA", aidx, 2)
                self.gen(rhs)
                self.emit(BIN_OP[binop])
            else:
                self.gen(rhs)
            self.emit("STA", aidx, 2)

    def lookup_local(self, name):
        for s in reversed(self.scopes):
            if name in s:
                return s[name]
        return None

    def lookup_var(self, tok):
        slot = self.lookup_local(tok.val) if self.cur is not self.ginit else None
        if slot is not None:
            return "local", slot
        if tok.val in self.globals:
            return "global", self.globals[tok.val]
        if tok.val in self.consts:
            raise CompileError(f"'{tok.val}' is a const and cannot be changed", tok.line)
        if tok.val in self.arrays:
            raise CompileError(f"'{tok.val}' is an array: use {tok.val}[i]", tok.line)
        raise CompileError(f"unknown variable '{tok.val}'", tok.line)

    def lookup_array(self, tok):
        if tok.val in self.arrays and self.lookup_local(tok.val) is None:
            return self.arrays[tok.val][0]
        raise CompileError(f"'{tok.val}' is not an array", tok.line)

    # ---------- expressions -> tree
    def expr(self, level=0):
        if level == len(BINARY_LEVELS):
            return self.unary()
        left = self.expr(level + 1)
        while self.peek().kind == "op" and self.peek().val in BINARY_LEVELS[level]:
            op = self.next()
            right = self.expr(level + 1)
            left = ("bin", op.val, left, right, op.line)
        return left

    def unary(self):
        t = self.peek()
        if t.kind == "op" and t.val in ("-", "!", "~"):
            self.next()
            return ("un", t.val, self.unary(), t.line)
        if t.kind == "op" and t.val == "+":
            self.next()
            return self.unary()
        return self.primary()

    def primary(self):
        t = self.next()
        if t.kind == "num":
            return ("num", t.val)
        if t.kind == "kw" and t.val in ("true", "false"):
            return ("num", 1 if t.val == "true" else 0)
        if t.kind == "str":
            return ("num", self.string_id(t.val, t.line))
        if t.kind == "op" and t.val == "(":
            e = self.expr()
            self.expect("op", ")")
            return e
        if t.kind == "name":
            if self.accept("op", "("):
                args = []
                if not self.at("op", ")"):
                    while True:
                        if t.val == "len" and self.at("name"):
                            args.append(("rawname", self.next()))
                        else:
                            args.append(self.expr())
                        if not self.accept("op", ","):
                            break
                self.expect("op", ")")
                return ("call", t.val, args, t.line)
            if self.accept("op", "["):
                ix = self.expr()
                self.expect("op", "]")
                return ("idx", t, ix)
            return ("name", t)
        got = "end of file" if t.kind == "eof" else repr(t.val)
        raise CompileError(f"expected a value, found {got}", t.line)

    def string_id(self, s, line):
        if len(s) > MAX_STRING_LEN:
            raise CompileError(f"string longer than {MAX_STRING_LEN} characters", line)
        if s not in self.string_ids:
            if len(self.strings) >= MAX_STRINGS:
                raise CompileError(f"too many different strings (max {MAX_STRINGS})", line)
            self.string_ids[s] = len(self.strings)
            self.strings.append(s)
        return self.string_ids[s]

    def fold(self, e):
        k = e[0]
        if k == "name":
            tok = e[1]
            is_local = self.lookup_local(tok.val) is not None     # a local variable hides a const / sprite
            if not is_local and tok.val in self.consts:
                return ("num", self.consts[tok.val])
            if not is_local and tok.val in self.sprites:
                return ("num", self.sprites[tok.val])
            if self.cur is None:
                raise CompileError(f"'{tok.val}' is not a constant", tok.line)
            return e
        if k == "un":
            a = self.fold(e[2])
            if a[0] == "num":
                if e[1] == "-": return ("num", i32(-a[1]))
                if e[1] == "!": return ("num", int(a[1] == 0))
                return ("num", i32(~a[1]))
            return ("un", e[1], a, e[3])
        if k == "bin":
            a, b = self.fold(e[2]), self.fold(e[3])
            if a[0] == "num" and b[0] == "num":
                return ("num", eval_bin(e[1], a[1], b[1], e[4]))
            return ("bin", e[1], a, b, e[4])
        if k == "call":
            name, args, line = e[1], e[2], e[3]
            if name == "len":
                if len(args) != 1 or args[0][0] != "rawname" or args[0][1].val not in self.arrays:
                    raise CompileError("len() takes an array name", line)
                return ("num", self.arrays[args[0][1].val][1])
            if self.cur is None:
                raise CompileError("a constant cannot call a function", line)
            return ("call", name, [self.fold(a) for a in args], line)
        if k == "idx":
            if self.cur is None:
                raise CompileError("a constant cannot read an array", e[1].line)
            return ("idx", e[1], self.fold(e[2]))
        if k == "rawname":
            raise CompileError("an array name is only allowed inside len()", e[1].line)
        return e

    # ---------- code generation
    def emit(self, opname, arg=None, size=0):
        c = self.cur.code
        c.append(OP[opname])
        if size == 1:
            c.append(arg & 0xFF)
        elif size == 2:
            c += struct.pack("<H", arg)

    def emit_push(self, v):
        c = self.cur.code
        if -128 <= v <= 127:
            c.append(OP["PUSH8"]); c += struct.pack("<b", v)
        elif -32768 <= v <= 32767:
            c.append(OP["PUSH16"]); c += struct.pack("<h", v)
        else:
            c.append(OP["PUSH32"]); c += struct.pack("<i", v)

    def emit_jump(self, opname, target=None):
        c = self.cur.code
        c.append(OP[opname])
        pos = len(c)
        c += struct.pack("<H", target if target is not None else 0)
        self.cur.relocs.append(pos)
        return pos

    def patch(self, pos):
        struct.pack_into("<H", self.cur.code, pos, len(self.cur.code))

    def gen(self, e):
        k = e[0]
        if k == "num":
            self.emit_push(e[1])
        elif k == "name":
            tok = e[1]
            slot = self.lookup_local(tok.val) if self.cur is not self.ginit else None
            if slot is not None:
                self.emit("LDL", slot, 1)
            elif tok.val in self.globals:
                self.emit("LDG", self.globals[tok.val], 2)
            elif tok.val in self.arrays:
                raise CompileError(f"'{tok.val}' is an array: use {tok.val}[i] or len({tok.val})", tok.line)
            elif tok.val in self.funcs or tok.val in NATIVE:
                raise CompileError(f"'{tok.val}' is a function: call it with ()", tok.line)
            else:
                raise CompileError(f"unknown name '{tok.val}'", tok.line)
        elif k == "idx":
            aidx = self.lookup_array(e[1])
            self.gen(e[2])
            self.emit("LDA", aidx, 2)
        elif k == "un":
            self.gen(e[2])
            self.emit({"-": "NEG", "!": "NOT", "~": "BNOT"}[e[1]])
        elif k == "bin":
            op = e[1]
            if op in ("&&", "||"):
                self.gen(e[2])
                self.emit("BOOL")
                self.emit("DUP")
                j = self.emit_jump("JZ" if op == "&&" else "JNZ")
                self.emit("POP")
                self.gen(e[3])
                self.emit("BOOL")
                self.patch(j)
            else:
                self.gen(e[2])
                self.gen(e[3])
                self.emit(BIN_OP[op])
        elif k == "call":
            name, args, line = e[1], e[2], e[3]
            if name in NATIVE:
                nid, argc = NATIVE[name]
                if len(args) != argc:
                    raise CompileError(f"{name}() takes {argc} argument(s), got {len(args)}", line)
                for a in args:
                    self.gen(a)
                self.cur.code += bytes([OP["NCALL"], nid, argc])
            elif name in self.funcs:
                f = self.funcs[name]
                if len(args) != len(f.params):
                    raise CompileError(f"{name}() takes {len(f.params)} argument(s), got {len(args)}", line)
                if self.cur is self.ginit:
                    raise CompileError("variable initial values cannot call your own functions; set them in init()", line)
                for a in args:
                    self.gen(a)
                self.emit("CALL", list(self.funcs).index(name), 2)
            else:
                raise CompileError(f"unknown function '{name}'", line)
        else:
            raise AssertionError(e)

    # ---------- linking
    def link(self):
        if "update" not in self.funcs:
            raise CompileError("the game needs fn update() { ... } (called every frame)", self.peek().line)
        for f in self.funcs.values():
            if not f.defined:
                raise CompileError(f"function '{f.name}' has no body", f.line)
        names = list(self.funcs)             # CALL operands use this order
        start = self.ginit
        self.cur = start
        if "init" in self.funcs:
            self.emit("CALL", names.index("init"), 2)
            self.emit("POP")
        self.emit_push(0)
        self.emit("RET")
        self.cur = None
        all_funcs = [self.funcs[n] for n in names] + [start]
        if len(all_funcs) > MAX_FUNCS:
            raise CompileError(f"too many functions (max {MAX_FUNCS - 1})", 0)
        code = bytearray()
        table = []
        for f in all_funcs:
            base = len(code)
            body = bytearray(f.code)
            for r in f.relocs:
                (tgt,) = struct.unpack_from("<H", body, r)
                struct.pack_into("<H", body, r, tgt + base)
            code += body
            table.append((base, len(f.params), f.nlocals))
            if len(code) > MAX_CODE:
                raise CompileError(f"game code is too big (max {MAX_CODE} bytes)", f.line)
        title = (self.title or self.name)[:TITLE_LEN]
        out = bytearray()
        out += MAGIC
        out += struct.pack("<BBHHHHHHHHH", FORMAT_VERSION, self.fps, len(self.globals), len(self.array_lens),
                           len(all_funcs), len(self.strings), len(self.sprite_data),
                           len(all_funcs) - 1, names.index("update"), len(code), 0)
        out += title.encode("ascii").ljust(TITLE_LEN, b"\0")
        assert len(out) == HEADER_SIZE
        for ln in self.array_lens:
            out += struct.pack("<H", ln)
        for base, np_, nl in table:
            out += struct.pack("<HBB", base, np_, nl)
        for s in self.strings:
            b = s.encode("ascii")
            out += bytes([len(b)]) + b
        for w, h, d in self.sprite_data:
            out += bytes([w, h]) + d
        out += code
        out += struct.pack("<I", zlib.crc32(bytes(out)) & 0xFFFFFFFF)
        if len(out) > MAX_FILE:
            raise CompileError(f"game file is too big ({len(out)} > {MAX_FILE} bytes)", 0)
        return bytes(out)


def compile_source(src, name="game"):
    return Compiler(src, name).compile()


# ---------------------------------------------------------------- loader (mirrors esLoad in escript.cpp)
class EsError(Exception):
    def __init__(self, code, pc=0):
        super().__init__(f"{ERR_NAMES.get(code, code)} (pc {pc})")
        self.code, self.pc = code, pc


class Program:
    pass


def load(data):
    """Parse and fully validate a .eyg file. Raises EsError(E_BAD_FILE / E_BAD_CODE)."""
    n = len(data)
    if n < HEADER_SIZE + 4 or n > MAX_FILE or data[:4] != MAGIC:
        raise EsError(E_BAD_FILE)
    (crc,) = struct.unpack_from("<I", data, n - 4)
    if zlib.crc32(data[:n - 4]) & 0xFFFFFFFF != crc:
        raise EsError(E_BAD_FILE)
    (ver, fps, ng, na, nf, ns, nsp, initf, updf, clen, _res) = struct.unpack_from("<BBHHHHHHHHH", data, 4)
    if ver != FORMAT_VERSION or not 1 <= fps <= 60 or ng > MAX_GLOBALS or na > MAX_ARRAYS or not 1 <= nf <= MAX_FUNCS \
            or ns > MAX_STRINGS or nsp > MAX_SPRITES or not 1 <= clen <= MAX_CODE \
            or (initf != NO_FUNC and initf >= nf) or updf >= nf:
        raise EsError(E_BAD_FILE)
    P = Program()
    P.fps, P.nglobals = fps, ng
    title = data[24:40]
    P.title = title.split(b"\0")[0].decode("ascii", "replace")
    pos = HEADER_SIZE
    end = n - 4

    def need(k):
        if pos + k > end:
            raise EsError(E_BAD_FILE)

    P.arrays, total = [], 0
    for _ in range(na):
        need(2)
        (ln,) = struct.unpack_from("<H", data, pos); pos += 2
        if not 1 <= ln <= MAX_ARRAY_CELLS:
            raise EsError(E_BAD_FILE)
        P.arrays.append((total, ln))
        total += ln
    if total > MAX_ARRAY_CELLS:
        raise EsError(E_BAD_FILE)
    P.cells = total
    P.funcs = []
    for _ in range(nf):
        need(4)
        entry, np_, nl = struct.unpack_from("<HBB", data, pos); pos += 4
        if entry >= clen or np_ > nl or np_ > MAX_PARAMS:
            raise EsError(E_BAD_FILE)
        P.funcs.append((entry, np_, nl))
    if (initf != NO_FUNC and P.funcs[initf][1]) or P.funcs[updf][1]:
        raise EsError(E_BAD_FILE)
    P.init, P.update = initf, updf
    P.strings = []
    for _ in range(ns):
        need(1)
        ln = data[pos]; pos += 1
        need(ln)
        s = data[pos:pos + ln]; pos += ln
        if ln > MAX_STRING_LEN or any(not 32 <= ch <= 126 for ch in s):
            raise EsError(E_BAD_FILE)
        P.strings.append(s.decode("ascii"))
    P.sprites = []
    for _ in range(nsp):
        need(2)
        w, h = data[pos], data[pos + 1]; pos += 2
        if not (1 <= w <= 128 and 1 <= h <= 64):
            raise EsError(E_BAD_FILE)
        k = (w + 7) // 8 * h
        need(k)
        P.sprites.append((w, h, data[pos:pos + k])); pos += k
    if end - pos != clen:
        raise EsError(E_BAD_FILE)
    code = data[pos:end]
    P.code = code
    # --- code check: every instruction decodes, every operand is in range, control stays inside its function
    starts = bytearray(clen)
    pc = 0
    while pc < clen:
        op = code[pc]
        if op >= len(OPS) or pc + 1 + OPLEN[op] > clen:
            raise EsError(E_BAD_CODE, pc)
        starts[pc] = 1
        pc += 1 + OPLEN[op]
    entries = sorted(set(f[0] for f in P.funcs))
    for e in entries:
        if not starts[e]:
            raise EsError(E_BAD_CODE, e)
    if entries[0] != 0:
        raise EsError(E_BAD_CODE, 0)
    nloc_at = {}
    for f in P.funcs:
        nloc_at[f[0]] = max(nloc_at.get(f[0], 0), f[2])
    owner = [0] * clen          # function start of each byte
    bounds = entries + [clen]
    for i in range(len(entries)):
        for b in range(bounds[i], bounds[i + 1]):
            owner[b] = entries[i]
    pc = 0
    last_op = {}
    while pc < clen:
        op = code[pc]
        name = OPS[op][0]
        f0 = owner[pc]
        if name in ("LDG", "STG"):
            (ix,) = struct.unpack_from("<H", code, pc + 1)
            if ix >= ng: raise EsError(E_BAD_CODE, pc)
        elif name in ("LDA", "STA"):
            (ix,) = struct.unpack_from("<H", code, pc + 1)
            if ix >= na: raise EsError(E_BAD_CODE, pc)
        elif name in ("LDL", "STL"):
            if code[pc + 1] >= nloc_at[f0]: raise EsError(E_BAD_CODE, pc)
        elif name in ("JMP", "JZ", "JNZ"):
            (t,) = struct.unpack_from("<H", code, pc + 1)
            if t >= clen or not starts[t] or owner[t] != f0: raise EsError(E_BAD_CODE, pc)
        elif name == "CALL":
            (ix,) = struct.unpack_from("<H", code, pc + 1)
            if ix >= nf: raise EsError(E_BAD_CODE, pc)
        elif name == "NCALL":
            if code[pc + 1] >= len(NATIVES) or code[pc + 2] != NATIVES[code[pc + 1]][1]: raise EsError(E_BAD_CODE, pc)
        last_op[f0] = (pc, name)
        pc += 1 + OPLEN[op]
    for e in entries:   # a function must not run off its end into the next one
        lp, lname = last_op[e]
        if lname not in ("RET", "JMP"):
            raise EsError(E_BAD_CODE, lp)
    return P


# ---------------------------------------------------------------- screen (pixel-exact copy of Adafruit GFX + SSD1306 drawing)
FONT_FILE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "glcdfont.bin")


class Screen:
    W, H = 128, 64

    def __init__(self):
        self.px = bytearray(self.W * self.H)
        self.font = None
        if os.path.exists(FONT_FILE):
            with open(FONT_FILE, "rb") as fh:
                self.font = fh.read()

    def clear(self):
        self.px[:] = bytes(self.W * self.H)

    def pixel(self, x, y, c):
        if 0 <= x < self.W and 0 <= y < self.H:
            i = y * self.W + x
            if c == 1: self.px[i] = 1
            elif c == 0: self.px[i] = 0
            else: self.px[i] ^= 1

    def get(self, x, y):
        return self.px[y * self.W + x] if 0 <= x < self.W and 0 <= y < self.H else 0

    def hline(self, x, y, w, c):
        for i in range(w):
            self.pixel(x + i, y, c)

    def vline(self, x, y, h, c):
        for i in range(h):
            self.pixel(x, y + i, c)

    def line(self, x0, y0, x1, y1, c):
        if x0 == x1:
            if y0 > y1: y0, y1 = y1, y0
            self.vline(x0, y0, y1 - y0 + 1, c); return
        if y0 == y1:
            if x0 > x1: x0, x1 = x1, x0
            self.hline(x0, y0, x1 - x0 + 1, c); return
        steep = abs(y1 - y0) > abs(x1 - x0)
        if steep:
            x0, y0, x1, y1 = y0, x0, y1, x1
        if x0 > x1:
            x0, x1, y0, y1 = x1, x0, y1, y0
        dx, dy = x1 - x0, abs(y1 - y0)
        err = dx // 2
        ystep = 1 if y0 < y1 else -1
        while x0 <= x1:
            if steep: self.pixel(y0, x0, c)
            else: self.pixel(x0, y0, c)
            err -= dy
            if err < 0:
                y0 += ystep
                err += dx
            x0 += 1

    def rect(self, x, y, w, h, c):
        self.hline(x, y, w, c); self.hline(x, y + h - 1, w, c)
        self.vline(x, y, h, c); self.vline(x + w - 1, y, h, c)

    def frect(self, x, y, w, h, c):
        for i in range(x, x + w):
            self.vline(i, y, h, c)

    def circle(self, x0, y0, r, c):
        f, ddx, ddy, x, y = 1 - r, 1, -2 * r, 0, r
        self.pixel(x0, y0 + r, c); self.pixel(x0, y0 - r, c)
        self.pixel(x0 + r, y0, c); self.pixel(x0 - r, y0, c)
        while x < y:
            if f >= 0:
                y -= 1; ddy += 2; f += ddy
            x += 1; ddx += 2; f += ddx
            for a, b in ((x, y), (-x, y), (x, -y), (-x, -y), (y, x), (-y, x), (y, -x), (-y, -x)):
                self.pixel(x0 + a, y0 + b, c)

    def fcircle(self, x0, y0, r, c):
        self.vline(x0, y0 - r, 2 * r + 1, c)
        f, ddx, ddy, x, y = 1 - r, 1, -2 * r, 0, r
        px, py, delta = x, y, 1
        while x < y:
            if f >= 0:
                y -= 1; ddy += 2; f += ddy
            x += 1; ddx += 2; f += ddx
            if x < y + 1:
                self.vline(x0 + x, y0 - y, 2 * y + delta, c)
                self.vline(x0 - x, y0 - y, 2 * y + delta, c)
            if y != py:
                self.vline(x0 + py, y0 - px, 2 * px + delta, c)
                self.vline(x0 - py, y0 - px, 2 * px + delta, c)
                py = y
            px = x

    def ftri(self, x0, y0, x1, y1, x2, y2, c):
        if y0 > y1: y0, y1, x0, x1 = y1, y0, x1, x0
        if y1 > y2: y2, y1, x2, x1 = y1, y2, x1, x2
        if y0 > y1: y0, y1, x0, x1 = y1, y0, x1, x0
        if y0 == y2:
            a = b = x0
            if x1 < a: a = x1
            elif x1 > b: b = x1
            if x2 < a: a = x2
            elif x2 > b: b = x2
            self.hline(a, y0, b - a + 1, c)
            return
        dx01, dy01, dx02, dy02, dx12, dy12 = x1 - x0, y1 - y0, x2 - x0, y2 - y0, x2 - x1, y2 - y1
        sa = sb = 0
        last = y1 if y1 == y2 else y1 - 1
        y = y0
        while y <= last:
            a = x0 + ctrunc(sa, dy01)
            b = x0 + ctrunc(sb, dy02)
            sa += dx01; sb += dx02
            if a > b: a, b = b, a
            self.hline(a, y, b - a + 1, c)
            y += 1
        sa = dx12 * (y - y1)
        sb = dx02 * (y - y0)
        while y <= y2:
            a = x1 + ctrunc(sa, dy12)
            b = x0 + ctrunc(sb, dy02)
            sa += dx12; sb += dx02
            if a > b: a, b = b, a
            self.hline(a, y, b - a + 1, c)
            y += 1

    def char(self, x, y, ch, c, size):
        if x >= self.W or y >= self.H or x + 6 * size - 1 < 0 or y + 8 * size - 1 < 0:
            return
        for i in range(5):
            if self.font:
                line = self.font[ch * 5 + i]
            else:   # no font file yet: draw a box so previews still show where text is
                line = 0x7F if ch != 32 else 0
            for j in range(8):
                if line & 1:
                    if size == 1: self.pixel(x + i, y + j, c)
                    else: self.frect(x + i * size, y + j * size, size, size, c)
                line >>= 1

    def text(self, x, y, s, c, size):
        for ch in s.encode("ascii"):
            self.char(x, y, ch, c, size)
            x += 6 * size

    def sprite(self, x, y, w, h, data, c):
        bw = (w + 7) // 8
        for j in range(h):
            for i in range(w):
                if data[j * bw + i // 8] & (0x80 >> (i & 7)):
                    self.pixel(x + i, y + j, c)

    def to_ssd1306(self):
        """Same byte layout as Adafruit_SSD1306::getBuffer() (rotation 0)."""
        buf = bytearray(1024)
        for y in range(self.H):
            for x in range(self.W):
                if self.px[y * self.W + x]:
                    buf[x + (y // 8) * 128] |= 1 << (y & 7)
        return bytes(buf)

    def from_ssd1306(self, buf):
        for y in range(self.H):
            for x in range(self.W):
                self.px[y * self.W + x] = (buf[x + (y // 8) * 128] >> (y & 7)) & 1

    def png(self, path, scale=4):
        from PIL import Image
        img = Image.new("1", (self.W, self.H))
        img.putdata([255 if p else 0 for p in self.px])
        img.resize((self.W * scale, self.H * scale), Image.NEAREST).save(path)

    def ascii(self):
        return "\n".join("".join("#" if self.px[y * self.W + x] else "." for x in range(self.W)) for y in range(self.H))


def ctrunc(a, b):
    q = abs(a) // abs(b)
    return q if (a < 0) == (b < 0) else -q


def cl(v, lo=-1000, hi=1000):
    return lo if v < lo else hi if v > hi else v


def color(c):
    return 0 if c == 0 else 2 if c == 2 else 1


# ---------------------------------------------------------------- VM (mirrors escript.cpp exactly)
class VM:
    def __init__(self, data, screen=None, best=0):
        self.P = load(data)
        self.screen = screen or Screen()
        self.best_score = best
        self.out = []            # print() values
        self.tap = 0
        self.down = 0
        self.ms = 0
        self.frame = 0
        self.rng = 0x2545F491
        self.reset()

    def reset(self):
        self.g = [0] * self.P.nglobals
        self.cells = [0] * self.P.cells
        self.frame = 0
        self.gameover_score = None

    def next_rand(self):
        x = self.rng
        x ^= (x << 13) & 0xFFFFFFFF
        x ^= x >> 17
        x ^= (x << 5) & 0xFFFFFFFF
        self.rng = x
        return x

    def native(self, nid, a):
        name = NATIVES[nid][0]
        s = self.screen
        if name == "cls": s.clear(); return 0
        if name == "pixel": s.pixel(cl(a[0]), cl(a[1]), color(a[2])); return 0
        if name == "line": s.line(cl(a[0]), cl(a[1]), cl(a[2]), cl(a[3]), color(a[4])); return 0
        if name in ("rect", "frect"):
            x, y, w, h = cl(a[0]), cl(a[1]), cl(a[2], 0), cl(a[3], 0)
            if w > 0 and h > 0:
                (s.rect if name == "rect" else s.frect)(x, y, w, h, color(a[4]))
            return 0
        if name in ("circle", "fcircle"):
            r = cl(a[2], -1, 200)
            if r >= 0:
                (s.circle if name == "circle" else s.fcircle)(cl(a[0]), cl(a[1]), r, color(a[3]))
            return 0
        if name == "tri":
            p = [cl(v) for v in a[:6]]
            c = color(a[6])
            s.line(p[0], p[1], p[2], p[3], c); s.line(p[2], p[3], p[4], p[5], c); s.line(p[4], p[5], p[0], p[1], c)
            return 0
        if name == "ftri":
            p = [cl(v) for v in a[:6]]
            s.ftri(*p, color(a[6]))
            return 0
        if name == "text":
            if 0 <= a[2] < len(self.P.strings):
                s.text(cl(a[0]), cl(a[1]), self.P.strings[a[2]], 1, cl(a[3], 1, 4))
            return 0
        if name == "num":
            s.text(cl(a[0]), cl(a[1]), str(a[2]), 1, cl(a[3], 1, 4))
            return 0
        if name == "ctext":
            if 0 <= a[1] < len(self.P.strings):
                st, sz = self.P.strings[a[1]], cl(a[2], 1, 4)
                s.text(ctrunc(128 - len(st) * 6 * sz, 2), cl(a[0]), st, 1, sz)
            return 0
        if name == "draw":
            if 0 <= a[2] < len(self.P.sprites):
                w, h, d = self.P.sprites[a[2]]
                s.sprite(cl(a[0]), cl(a[1]), w, h, d, color(a[3]))
            return 0
        if name == "getpx": return s.get(a[0], a[1])
        if name == "tap": return self.tap
        if name == "down": return self.down
        if name == "ms": return i32(self.ms)
        if name == "frame": return self.frame
        if name == "rnd":
            lo, hi = a[0], a[1]
            if lo > hi: lo, hi = hi, lo
            rng = hi - lo + 1
            return i32(lo + self.next_rand() % rng)
        if name == "seed": self.rng = (a[0] & 0xFFFFFFFF) or 0x9E3779B9; return 0
        if name == "sin": return isin(a[0])
        if name == "cos": return icos(a[0])
        if name == "abs": return i32(abs(a[0]))
        if name == "min": return min(a[0], a[1])
        if name == "max": return max(a[0], a[1])
        if name == "clamp": return a[1] if a[0] < a[1] else a[2] if a[0] > a[2] else a[0]
        if name == "sqrt": return math.isqrt(a[0]) if a[0] > 0 else 0
        if name == "hit":
            ax, ay, aw, ah, bx, by, bw, bh = a
            return int(ax < bx + bw and bx < ax + aw and ay < by + bh and by < ay + ah)
        if name == "gameover": self.gameover_score = a[0]; return 0
        if name == "best": return self.best_score
        if name == "print": self.out.append(a[0]); return 0
        raise AssertionError(name)

    def call(self, fn):
        """Run function fn. Returns 'done' or 'gameover'; raises EsError on a runtime error."""
        P, code = self.P, self.P.code
        self.gameover_score = None
        st = [0] * STACK_SIZE
        frames = []
        entry, np_, nl = P.funcs[fn]
        sp, base, nloc, pc = nl, 0, nl, entry
        budget = BUDGET
        while True:
            if budget <= 0:
                raise EsError(E_BUDGET, pc)
            budget -= 1
            if pc >= len(code):
                raise EsError(E_BAD_CODE, pc)
            op = code[pc]
            at = pc
            name = OPS[op][0]
            pc += 1
            floor = base + nloc

            def pop():
                nonlocal sp
                if sp <= floor:
                    raise EsError(E_STACK_UNDER, at)
                sp -= 1
                return st[sp]

            def push(v):
                nonlocal sp
                if sp >= STACK_SIZE:
                    raise EsError(E_STACK_OVER, at)
                st[sp] = v
                sp += 1

            if name == "PUSH8": push(struct.unpack_from("<b", code, pc)[0]); pc += 1
            elif name == "PUSH16": push(struct.unpack_from("<h", code, pc)[0]); pc += 2
            elif name == "PUSH32": push(struct.unpack_from("<i", code, pc)[0]); pc += 4
            elif name == "POP": pop()
            elif name == "DUP": v = pop(); push(v); push(v)
            elif name == "LDG": push(self.g[struct.unpack_from("<H", code, pc)[0]]); pc += 2
            elif name == "STG": self.g[struct.unpack_from("<H", code, pc)[0]] = pop(); pc += 2
            elif name == "LDL":
                ix = code[pc]; pc += 1
                if ix >= nloc: raise EsError(E_BAD_CODE, at)
                push(st[base + ix])
            elif name == "STL":
                ix = code[pc]; pc += 1
                if ix >= nloc: raise EsError(E_BAD_CODE, at)
                st[base + ix] = pop()
            elif name in ("LDA", "STA"):
                off, ln = P.arrays[struct.unpack_from("<H", code, pc)[0]]; pc += 2
                if name == "STA":
                    v = pop(); ix = pop()
                    if not 0 <= ix < ln: raise EsError(E_INDEX, at)
                    self.cells[off + ix] = v
                else:
                    ix = pop()
                    if not 0 <= ix < ln: raise EsError(E_INDEX, at)
                    push(self.cells[off + ix])
            elif name in ("NEG", "NOT", "BNOT", "BOOL"):
                v = pop()
                push(i32(-v) if name == "NEG" else int(v == 0) if name == "NOT" else i32(~v) if name == "BNOT" else int(v != 0))
            elif name in ("ADD", "SUB", "MUL", "DIV", "MOD", "AND", "OR", "XOR", "SHL", "SHR", "EQ", "NE", "LT", "LE", "GT", "GE"):
                b = pop(); a = pop()
                if name in ("DIV", "MOD") and b == 0: raise EsError(E_DIV_ZERO, at)
                sym = {"ADD": "+", "SUB": "-", "MUL": "*", "DIV": "/", "MOD": "%", "AND": "&", "OR": "|", "XOR": "^",
                       "SHL": "<<", "SHR": ">>", "EQ": "==", "NE": "!=", "LT": "<", "LE": "<=", "GT": ">", "GE": ">="}[name]
                push(eval_bin(sym, a, b, 0))
            elif name == "JMP": pc = struct.unpack_from("<H", code, pc)[0]
            elif name in ("JZ", "JNZ"):
                t = struct.unpack_from("<H", code, pc)[0]; pc += 2
                v = pop()
                if (v == 0) == (name == "JZ"): pc = t
            elif name == "CALL":
                fi = struct.unpack_from("<H", code, pc)[0]; pc += 2
                e2, np2, nl2 = P.funcs[fi]
                if len(frames) >= CALL_DEPTH - 1: raise EsError(E_CALL_DEPTH, at)
                if sp - np2 < floor: raise EsError(E_STACK_UNDER, at)
                if sp - np2 + nl2 > STACK_SIZE: raise EsError(E_STACK_OVER, at)
                frames.append((pc, base, nloc))
                base = sp - np2
                for k in range(np2, nl2): st[base + k] = 0
                sp = base + nl2
                nloc, pc = nl2, e2
            elif name == "RET":
                v = pop()
                if not frames:
                    self.last_steps = BUDGET - budget
                    return "done"
                sp = base
                pc, base, nloc = frames.pop()
                st[sp] = v; sp += 1
            elif name == "NCALL":
                nid, argc = code[pc], code[pc + 1]; pc += 2
                if sp - argc < floor: raise EsError(E_STACK_UNDER, at)
                args = st[sp - argc:sp]; sp -= argc
                r = self.native(nid, args)
                push(i32(r))
                if self.gameover_score is not None:
                    self.last_steps = BUDGET - budget
                    return "gameover"
            else:
                raise EsError(E_BAD_CODE, at)

    def start(self):
        self.reset()
        return self.call(len(self.P.funcs) - 1 if self.P.init == NO_FUNC else self.P.init)

    def step(self, tap=0, down=0, ms=None):
        self.tap, self.down = tap, down
        self.ms = ms if ms is not None else self.frame * (1000 // self.P.fps)
        self.frame = i32(self.frame + 1)
        return self.call(self.P.update)


# ---------------------------------------------------------------- disassembler
def disasm(data):
    P = load(data)
    code, out, pc = P.code, [], 0
    starts = {f[0]: i for i, f in enumerate(P.funcs)}
    while pc < len(code):
        if pc in starts:
            i = starts[pc]
            tag = " (init)" if i == P.init else " (update)" if i == P.update else ""
            out.append(f"func {i}{tag}: params={P.funcs[i][1]} locals={P.funcs[i][2]}")
        op = code[pc]
        name, n = OPS[op]
        arg = ""
        if name == "PUSH8": arg = struct.unpack_from("<b", code, pc + 1)[0]
        elif name == "PUSH16": arg = struct.unpack_from("<h", code, pc + 1)[0]
        elif name == "PUSH32": arg = struct.unpack_from("<i", code, pc + 1)[0]
        elif name == "NCALL": arg = NATIVES[code[pc + 1]][0]
        elif n == 1: arg = code[pc + 1]
        elif n == 2: arg = struct.unpack_from("<H", code, pc + 1)[0]
        out.append(f"  {pc:5d}  {name:7s} {arg}")
        pc += 1 + n
    return "\n".join(out)


# ---------------------------------------------------------------- command line
def main(argv):
    import argparse
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("build", help="compile .es -> .eyg")
    b.add_argument("src")
    b.add_argument("-o", "--out")
    r = sub.add_parser("run", help="run a game headless (for checks and previews)")
    r.add_argument("src")
    r.add_argument("--frames", type=int, default=300)
    r.add_argument("--tap-every", type=int, default=0)
    r.add_argument("--seed", type=int, default=1)
    r.add_argument("--png")
    d = sub.add_parser("disasm", help="list the bytecode of a .es or .eyg file")
    d.add_argument("src")
    a = ap.parse_args(argv)

    def get_bytes(path):
        if path.endswith(".eyg"):
            return open(path, "rb").read()
        name = os.path.splitext(os.path.basename(path))[0]
        try:
            return compile_source(open(path, encoding="utf-8").read(), name)
        except CompileError as e:
            sys.exit(f"{path}: {e}")

    data = get_bytes(a.src)
    if a.cmd == "build":
        out = a.out or os.path.splitext(a.src)[0] + ".eyg"
        with open(out, "wb") as fh:
            fh.write(data)
        print(f"{out}: {len(data)} bytes")
    elif a.cmd == "disasm":
        print(disasm(data))
    else:
        vm = VM(data)
        vm.rng = a.seed or 1
        st = vm.start()
        f = 0
        while st != "gameover" and f < a.frames:
            tap = int(a.tap_every > 0 and f % a.tap_every == 0)
            st = vm.step(tap, tap)
            f += 1
        print(f"ran {f} frames, status={st}" + (f" score={vm.gameover_score}" if st == "gameover" else ""))
        if vm.out:
            print("print:", vm.out)
        if a.png:
            vm.screen.png(a.png)
            print("wrote", a.png)


if __name__ == "__main__":
    main(sys.argv[1:])
