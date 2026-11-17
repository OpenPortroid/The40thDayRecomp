"""as2dis.py's listing as pseudocode: the stack folded into expressions.

usage: py tools/loc/as2pseudo.py <listing.txt> [out.txt]

Statements keep the address of their last action, so jumps ("goto 1234")
read against them. A rough reading aid, not a decompiler: no loops or else
branches are rebuilt.
"""
import re, sys

LINE = re.compile(r'^(\s*)(\d+): (\w+) ?(.*)$')
FUNC = re.compile(r'^(\s*)(\d+): function (.*)$')
BIN = {'Add2': '+', 'Add': '+', 'Subtract': '-', 'Multiply': '*', 'Divide': '/', 'Modulo': '%', 'Equals2': '==',
       'Equals': '==', 'StrictEquals': '===', 'Less2': '<', 'Less': '<', 'Greater': '>', 'And': '&&', 'Or': '||',
       'BitAnd': '&', 'BitOr': '|', 'BitXor': '^', 'BitLShift': '<<', 'BitRShift': '>>', 'BitURShift': '>>>',
       'StringAdd': '+', 'StringEquals': 'eq', 'InstanceOf': 'instanceof', 'StringLess': 'lt'}


def split_push(arg):
    out, cur, q = [], '', None
    for ch in arg:
        if q:
            cur += ch
            if ch == q:
                q = None
        elif ch in "'\"":
            q = ch; cur += ch
        elif ch == ',':
            out.append(cur.strip()); cur = ''
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


def ident(s):
    return s[1:-1] if len(s) > 1 and s[0] == "'" and s[-1] == "'" and re.match(r'^[A-Za-z_$][\w$]*$', s[1:-1]) else None


def member(obj, name):
    n = ident(name)
    return '%s.%s' % (obj, n) if n else '%s[%s]' % (obj, name)


def run(lines):
    out = []
    st = []
    regs = {}
    pop = lambda: st.pop() if st else '?'
    for raw in lines:
        m = FUNC.match(raw)
        if m:
            st = []
            out.append('%s%s: function %s' % (m.group(1), m.group(2), m.group(3)))
            continue
        m = LINE.match(raw)
        if not m:
            if raw.strip() == '}':
                st = []
            out.append(raw)
            continue
        ind, at, op, arg = m.groups()
        emit = lambda s: out.append('%s%s: %s' % (ind, at, s))
        if op == 'Push':
            st.extend(split_push(arg))
        elif op == 'ConstantPool':
            pass
        elif op == 'Pop':
            v = pop()
            if v.endswith(')'):
                emit(v)
        elif op == 'PushDuplicate':
            v = pop(); st += [v, v]
        elif op == 'StackSwap':
            a = pop(); b = pop(); st += [a, b]
        elif op == 'GetVariable':
            n = pop(); st.append(ident(n) or 'eval(%s)' % n)
        elif op == 'SetVariable':
            v = pop(); n = pop(); emit('%s = %s' % (ident(n) or n, v))
        elif op == 'DefineLocal':
            v = pop(); n = pop(); emit('var %s = %s' % (ident(n) or n, v))
        elif op == 'DefineLocal2':
            n = pop(); emit('var %s' % (ident(n) or n))
        elif op == 'GetMember':
            n = pop(); o = pop(); st.append(member(o, n))
        elif op == 'SetMember':
            v = pop(); n = pop(); o = pop(); emit('%s = %s' % (member(o, n), v))
        elif op == 'CallFunction':
            n = pop(); k = pop(); args = [pop() for _ in range(int(k) if k.isdigit() else 0)]
            st.append('%s(%s)' % (ident(n) or n, ', '.join(args)))
        elif op == 'CallMethod':
            n = pop(); o = pop(); k = pop(); args = [pop() for _ in range(int(k) if k.isdigit() else 0)]
            f = o if n in ("''", 'undefined') else member(o, n)
            st.append('%s(%s)' % (f, ', '.join(args)))
        elif op == 'NewObject':
            n = pop(); k = pop(); args = [pop() for _ in range(int(k) if k.isdigit() else 0)]
            st.append('new %s(%s)' % (ident(n) or n, ', '.join(args)))
        elif op == 'NewMethod':
            n = pop(); o = pop(); k = pop(); args = [pop() for _ in range(int(k) if k.isdigit() else 0)]
            st.append('new %s(%s)' % (member(o, n), ', '.join(args)))
        elif op == 'InitArray':
            k = pop(); st.append('[%s]' % ', '.join(pop() for _ in range(int(k) if k.isdigit() else 0)))
        elif op == 'InitObject':
            k = pop(); kv = []
            for _ in range(int(k) if k.isdigit() else 0):
                v = pop(); n = pop(); kv.append('%s: %s' % (n, v))
            st.append('{%s}' % ', '.join(kv))
        elif op in BIN:
            b = pop(); a = pop(); st.append('(%s %s %s)' % (a, BIN[op], b))
        elif op == 'Not':
            st.append('!%s' % pop())
        elif op in ('Increment', 'Decrement'):
            st.append('(%s %s 1)' % (pop(), '+' if op == 'Increment' else '-'))
        elif op in ('ToNumber', 'ToString', 'ToInteger', 'TypeOf'):
            st.append('%s(%s)' % (op, pop()))
        elif op == 'StoreRegister':
            v = st[-1] if st else '?'
            emit('%s = %s' % (arg, v))
            st[-1:] = [arg] if st else []
        elif op == 'If':
            emit('if %s goto %s' % (pop(), arg.split()[-1]))
        elif op == 'Jump':
            emit('goto %s' % arg.split()[-1])
        elif op == 'Return':
            emit('return %s' % pop())
        elif op == 'Delete':
            n = pop(); o = pop(); emit('delete %s' % member(o, n))
        elif op == 'Delete2':
            emit('delete %s' % pop())
        elif op == 'GetProperty':
            i = pop(); t = pop(); st.append('%s.prop[%s]' % (t, i))
        elif op == 'SetProperty':
            v = pop(); i = pop(); t = pop(); emit('%s.prop[%s] = %s' % (t, i, v))
        elif op == 'Enumerate2':
            st.append('enumerate(%s)' % pop())
        elif op == 'Extends':
            s = pop(); c = pop(); emit('%s extends %s' % (c, s))
        elif op == 'ImplementsOp':
            c = pop(); k = pop(); [pop() for _ in range(int(k) if k.isdigit() else 0)]; emit('%s implements ...' % c)
        elif op == 'Trace':
            emit('trace(%s)' % pop())
        elif op == 'GoToLabel':
            emit('gotoAndPlay(%r)' % arg)
        elif op in ('Play', 'Stop', 'NextFrame', 'PrevFrame', 'End'):
            emit(op)
        else:
            emit('%s %s   [stack %s]' % (op, arg, st[-3:]))
    return out


if __name__ == '__main__':
    text = '\n'.join(run(open(sys.argv[1], encoding='utf-8').read().splitlines())) + '\n'
    if len(sys.argv) > 2:
        open(sys.argv[2], 'w', encoding='utf-8').write(text)
    else:
        sys.stdout.write(text)
