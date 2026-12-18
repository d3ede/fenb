"""Synthetic tests for the geometry opportunity counters."""
from geometry import analyze, HEADER, STREAM_INFO, INDEXED, INDEX, STREAM, PATCH
from test_materials import packet, FRAME, FVF, BIND, DRAW, WORD


def check():
    setup = (packet(FRAME) + packet(FVF, payload=WORD.pack(0x112)) +
             packet(STREAM, payload=STREAM_INFO.pack(1,0,32)) +
             packet(INDEX, payload=WORD.pack(2)) + packet(BIND, 0, payload=WORD.pack(3)))
    first = packet(INDEXED, 4,0,0,3,0,1)
    second = packet(INDEXED, 4,0,0,3,3,1)
    world = packet(14, 256, payload=bytes(64))
    change = packet(11, 27, payload=WORD.pack(1))

    def read(data, count):
        payload = setup + data + packet(2)
        return analyze(HEADER.pack(0x31504646,2,64,64,1,count,3,0,0,0,HEADER.size+len(payload)) +
                       payload)['per_view'][0]

    row = read(first + world + first + change + first + second,4)
    assert row['instance_adjacent'] == 2 and row['instance_state'] == 1
    assert row['instance_world'] == 1 and row['contiguous_same_world'] == 1
    for separator, count in [(packet(PATCH,1),2), (packet(PATCH,2),2),
                             (packet(DRAW,6,0,2),3), (packet(BIND,0,payload=WORD.pack(4)),2),
                             (packet(7,3,0,payload=b'level'),2)]:
        row = read(first + separator + first,count)
        assert not row['instance_adjacent']
    try:
        read(first,2)
    except ValueError:
        pass
    else:
        raise AssertionError('Incorrect draw count accepted')


if __name__ == '__main__':
    check()
    print('PASS geometry, draw boundaries, revisions, instance vs batch keys')
