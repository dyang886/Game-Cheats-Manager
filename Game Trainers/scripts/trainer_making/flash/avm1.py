"""AVM1 (ActionScript 1/2) bytecode: read a SWF's action blocks, disassemble them, and assemble new ones.

For a game whose SWF runs in Ruffle: Ruffle reads a frame's, button's or clip event's actions from its
in-memory copy of the SWF each time they run, so a block rewritten there - same length, the rest padded
with ActionEnd - changes the game's code the way a byte patch changes a native one. This module makes the
replacement blocks; the trainer finds the original bytes in Ruffle's memory and writes them.

    python -I avm1.py <file.swf> --find <hex>          where a byte pattern sits in the SWF
    python -I avm1.py <file.swf> --dis <offset>        disassemble the block starting there
    python -I avm1.py <file.swf> --block <sprite>:<frame>   the frame's DoAction (sprite 0 = main timeline)
    python -I avm1.py <file.swf> --func <name>         where a DefineFunction's body sits

The SWF must be uncompressed (FWS), as FFDec's "Save as" or a decrypted dump gives it.
As a module: disassemble(data, start) -> (instructions, end); assemble(instructions) -> (bytes, marks);
do_actions(data) -> [(sprite, frame, offset, length)]; functions(data) -> [(name, header, body, size)].
An instruction is a tuple: ('Push', [values]), ('If', 'label'), ('Jump', 'label'), ('label', 'name'),
('ConstantPool', [strings]), ('GotoFrame', n), or (name,) for an action without operands. A pushed value
is str, int (pushed as a 32-bit int), float (a double), bool, None (null), or ('const', i) / ('reg', r).
"""
import struct
import sys

SIMPLE = {
    0x00: 'End', 0x04: 'NextFrame', 0x05: 'PrevFrame', 0x06: 'Play', 0x07: 'Stop', 0x0A: 'Add', 0x0B: 'Subtract',
    0x0C: 'Multiply', 0x0D: 'Divide', 0x0E: 'Equals', 0x0F: 'Less', 0x10: 'And', 0x11: 'Or', 0x12: 'Not',
    0x17: 'Pop', 0x18: 'ToInteger', 0x1C: 'GetVariable', 0x1D: 'SetVariable', 0x3C: 'DefineLocal',
    0x3D: 'CallFunction', 0x3E: 'Return', 0x47: 'Add2', 0x48: 'Less2', 0x49: 'Equals2', 0x4C: 'PushDuplicate',
    0x4E: 'GetMember', 0x4F: 'SetMember', 0x52: 'CallMethod', 0x50: 'Increment', 0x51: 'Decrement',
}
CODES = {v: k for k, v in SIMPLE.items()}
OP_GOTOFRAME, OP_CONSTPOOL, OP_PUSH, OP_JUMP, OP_IF = 0x81, 0x88, 0x96, 0x99, 0x9D


def _push_values(payload):
    values, p = [], 0
    while p < len(payload):
        t = payload[p]
        p += 1
        if t == 0:
            end = payload.index(0, p)
            values.append(payload[p:end].decode('latin-1'))
            p = end + 1
        elif t == 1:
            values.append(struct.unpack_from('<f', payload, p)[0])
            p += 4
        elif t == 2:
            values.append(None)
        elif t == 3:
            values.append(('undefined',))
        elif t == 4:
            values.append(('reg', payload[p]))
            p += 1
        elif t == 5:
            values.append(bool(payload[p]))
            p += 1
        elif t == 6:  # a double, stored as its high 32 bits then its low 32 bits
            hi, lo = struct.unpack_from('<II', payload, p)
            values.append(struct.unpack('<d', struct.pack('<II', lo, hi))[0])
            p += 8
        elif t == 7:
            values.append(struct.unpack_from('<i', payload, p)[0])
            p += 4
        elif t == 8:
            values.append(('const', payload[p]))
            p += 1
        elif t == 9:
            values.append(('const', struct.unpack_from('<H', payload, p)[0]))
            p += 2
        else:
            raise ValueError(f'push type {t}')
    return values


def disassemble(data, start, stop=None):
    """The actions from start to the block's ActionEnd (included), with branch targets as labels.
    With stop, read on to that offset instead: a block written with early Ends, or a function body."""
    raw, pos = [], start
    while stop is None or pos < stop:
        op = data[pos]
        if op < 0x80:
            raw.append((pos, op, b''))
            pos += 1
            if op == 0 and stop is None:
                break
        else:
            n = struct.unpack_from('<H', data, pos + 1)[0]
            raw.append((pos, op, data[pos + 3:pos + 3 + n]))
            pos += 3 + n
    targets = {}
    for at, op, payload in raw:
        if op in (OP_JUMP, OP_IF):
            dest = at + 5 + struct.unpack('<h', payload)[0]
            targets.setdefault(dest, f'L{dest - start:04x}')
    out = []
    for at, op, payload in raw:
        if at in targets:
            out.append(('label', targets[at]))
        if op in SIMPLE:
            out.append((SIMPLE[op],))
        elif op == OP_CONSTPOOL:
            count = struct.unpack_from('<H', payload)[0]
            strings = payload[2:].split(b'\0')[:count]
            out.append(('ConstantPool', [s.decode('latin-1') for s in strings]))
        elif op == OP_PUSH:
            out.append(('Push', _push_values(payload)))
        elif op in (OP_JUMP, OP_IF):
            dest = at + 5 + struct.unpack('<h', payload)[0]
            out.append(('Jump' if op == OP_JUMP else 'If', targets[dest]))
        elif op == OP_GOTOFRAME:
            out.append(('GotoFrame', struct.unpack('<H', payload)[0]))
        else:
            out.append(('Raw', op, payload))
    if pos in targets:  # a branch past the last action read
        out.append(('label', targets[pos]))
    return out, pos


def _encode_value(v, pool):
    if isinstance(v, tuple):
        kind = v[0]
        if kind == 'const':
            return bytes([8, v[1]]) if v[1] < 256 else bytes([9]) + struct.pack('<H', v[1])
        if kind == 'reg':
            return bytes([4, v[1]])
        if kind == 'undefined':
            return bytes([3])
        raise ValueError(v)
    if v is None:
        return bytes([2])
    if isinstance(v, bool):
        return bytes([5, int(v)])
    if isinstance(v, int):
        return bytes([7]) + struct.pack('<i', v)
    if isinstance(v, float):
        lo, hi = struct.unpack('<II', struct.pack('<d', v))
        return bytes([6]) + struct.pack('<II', hi, lo)
    if isinstance(v, str):
        if v in pool:
            i = pool.index(v)
            return bytes([8, i]) if i < 256 else bytes([9]) + struct.pack('<H', i)
        return bytes([0]) + v.encode('latin-1') + b'\0'
    raise ValueError(v)


def assemble(instructions, merge_pushes=True):
    """Bytes for the instructions. A str pushed while a ConstantPool holds it is pushed by its index;
    with merge_pushes, pushes in a row become one Push action. Returns (bytes, marks): marks maps a
    ('mark', name) placed in a Push's values to the offset of the value bytes after it."""
    pool = []
    seq = []
    for ins in instructions:
        if merge_pushes and ins[0] == 'Push' and seq and seq[-1][0] == 'Push':
            seq[-1] = ('Push', seq[-1][1] + list(ins[1]))
        else:
            seq.append(ins)

    def encode(labels):
        out = bytearray()
        marks, fixups = {}, []
        for ins in seq:
            op = ins[0]
            if op == 'label':
                labels[ins[1]] = len(out)
            elif op == 'ConstantPool':
                pool[:] = ins[1]
                body = struct.pack('<H', len(pool)) + b''.join(s.encode('latin-1') + b'\0' for s in pool)
                out += bytes([OP_CONSTPOOL]) + struct.pack('<H', len(body)) + body
            elif op == 'Push':
                body = bytearray()
                for v in ins[1]:
                    if isinstance(v, tuple) and v[0] == 'mark':
                        marks[v[1]] = len(out) + 3 + len(body) + 1  # past the push header and the type byte
                        continue
                    body += _encode_value(v, pool)
                out += bytes([OP_PUSH]) + struct.pack('<H', len(body)) + body
            elif op in ('Jump', 'If'):
                out += bytes([OP_JUMP if op == 'Jump' else OP_IF]) + struct.pack('<H', 2) + b'\0\0'
                fixups.append((len(out), ins[1]))
            elif op == 'GotoFrame':
                out += bytes([OP_GOTOFRAME]) + struct.pack('<HH', 2, ins[1])
            elif op == 'Raw':
                out += bytes([ins[1]]) + struct.pack('<H', len(ins[2])) + ins[2]
            else:
                out.append(CODES[op])
        for end, label in fixups:
            if label in labels:
                struct.pack_into('<h', out, end - 2, labels[label] - end)
        return bytes(out), marks

    labels = {}
    encode(labels)          # first pass places the labels
    return encode(labels)   # second pass fills in the branches


def show(instructions):
    lines = []
    for ins in instructions:
        if ins[0] == 'label':
            lines.append(f'{ins[1]}:')
        else:
            lines.append('    ' + ' '.join(repr(a) if not isinstance(a, str) else a for a in ins))
    return '\n'.join(lines)


def _tags(data, pos, end):
    while pos < end:
        code_len = struct.unpack_from('<H', data, pos)[0]
        code, length, head = code_len >> 6, code_len & 0x3F, 2
        if length == 0x3F:
            length, head = struct.unpack_from('<I', data, pos + 2)[0], 6
        yield code, pos + head, length
        pos += head + length
        if code == 0:
            break


def do_actions(data):
    """Every DoAction tag: (sprite, frame, offset of its actions, length); sprite 0 is the main timeline."""
    if data[:3] != b'FWS':
        raise ValueError('not an uncompressed SWF')
    nbits = data[8] >> 3
    out = []

    def walk(sprite, start, end):
        frame = 1
        for code, body, length in _tags(data, start, end):
            if code == 39:  # DefineSprite: id, frame count, its own tags
                walk(struct.unpack_from('<H', data, body)[0], body + 4, body + length)
            elif code == 12:  # DoAction
                out.append((sprite, frame, body, length))
            elif code == 1:  # ShowFrame
                frame += 1

    walk(0, 8 + (5 + 4 * nbits + 7) // 8 + 4, len(data))
    return out


def functions(data):
    """Every DefineFunction / DefineFunction2 in a DoAction: (name, header offset, body offset, body size).
    Both end their header with the body's size; the body follows the header as ordinary actions."""
    out = []
    for _sprite, _frame, start, length in do_actions(data):
        pos, end = start, start + length
        while pos < end and data[pos] != 0:
            op = data[pos]
            if op < 0x80:
                pos += 1
                continue
            n = struct.unpack_from('<H', data, pos + 1)[0]
            if op in (0x9B, 0x8E):
                payload = data[pos + 3:pos + 3 + n]
                name = payload[:payload.index(0)].decode('latin-1')
                size = struct.unpack_from('<H', payload, n - 2)[0]
                out.append((name, pos, pos + 3 + n, size))
            pos += 3 + n
    return out


def main():
    data = open(sys.argv[1], 'rb').read()
    if sys.argv[2] == '--block':
        sprite, frame = (int(x) for x in sys.argv[3].split(':'))
        for s, f, start, length in do_actions(data):
            if (s, f) == (sprite, frame):
                print(f'DoAction at {start:#x}, {length} bytes')
                print(show(disassemble(data, start)[0]))
    elif sys.argv[2] == '--func':
        for name, header, body, size in functions(data):
            if name == sys.argv[3]:
                print(f'{name}: header {header:#x}, body {body:#x}, {size} bytes')
                print(show(disassemble(data, body, body + size)[0]))
    elif sys.argv[2] == '--find':
        pat = bytes.fromhex(sys.argv[3])
        i = data.find(pat)
        while i >= 0:
            print(f'{i:#x}')
            i = data.find(pat, i + 1)
    elif sys.argv[2] == '--dis':
        start = int(sys.argv[3], 0)
        ins, end = disassemble(data, start)
        print(f'{start:#x}..{end:#x} ({end - start} bytes)')
        print(show(ins))


if __name__ == '__main__':
    main()
