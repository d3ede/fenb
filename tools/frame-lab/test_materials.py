"""Small synthetic frame-lab tapes. No graphics device or game resources."""
import hashlib
from fan_materials import analyze, HEADER, PACKET, WORD, FRAME, TEXTURE, LEVEL, MODEL, BIND, FVF, VS, DECL, DRAW


def packet(op, *fields, payload=b''):
    return (PACKET.pack(op, len(payload), *fields, *([0] * (6 - len(fields)))) +
            payload + bytes(-len(payload) & 3))


def check():
    image = b'abcdef'
    catalog = {hashlib.sha256(image).hexdigest(): ['synthetic']}
    fan = packet(DRAW, 6, 0, 2)
    setup = packet(BIND, 0, payload=WORD.pack(1)) + packet(FVF, payload=WORD.pack(0x102))
    first = (packet(FRAME) + packet(TEXTURE, 1, 2, 1) + packet(LEVEL, 1, 0, payload=image) +
             setup + packet(MODEL, 7) + fan + packet(VS, payload=WORD.pack(1)) + fan +
             packet(VS, payload=WORD.pack(0)) + packet(DECL, payload=WORD.pack(1)) + fan + packet(2))
    second = packet(FRAME) + setup + fan + packet(2)

    def decode(payload):
        return analyze(HEADER.pack(0x31504646, 2, 40, 40, 2, 4, 1, 0, 0, 0, HEADER.size + len(payload)) +
                       payload, catalog)

    result = decode(first + second)
    assert result['draws'] == 2
    material = result['materials'][0]
    assert material['in_model'] == 1 and material['names'] == ['synthetic']
    assert material['per_view'] == [1, 1]
    changed = packet(LEVEL, 1, 0, payload=b'xyz')
    assert decode(first + changed + second)['materials'][0]['names'] == []
    for bad in (first, first + second[:-1], first + second + changed[:-1]):
        try:
            decode(bad)
        except ValueError:
            continue
        raise AssertionError('Expected an incomplete tape to fail')
    print('PASS material classification, draw filters, dynamic textures and truncation')


if __name__ == '__main__':
    check()
