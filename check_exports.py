import struct, sys

def check_exports(path):
    with open(path, 'rb') as f:
        data = f.read()
    e_lfanew = struct.unpack_from('<I', data, 0x3C)[0]
    opt_size = struct.unpack_from('<H', data, e_lfanew + 20)[0]
    export_rva = struct.unpack_from('<I', data, e_lfanew + 24 + 96)[0]
    if export_rva == 0:
        return []
    num_sections = struct.unpack_from('<H', data, e_lfanew + 6)[0]
    section_start = e_lfanew + 24 + opt_size
    sections = []
    for i in range(num_sections):
        off = section_start + i * 40
        vs = struct.unpack_from('<I', data, off + 8)[0]
        vr = struct.unpack_from('<I', data, off + 12)[0]
        ro = struct.unpack_from('<I', data, off + 20)[0]
        sections.append((vr, vr + vs, ro))
    def rva_to_off(rva):
        for vstart, vend, roff in sections:
            if vstart <= rva < vend:
                return rva - vstart + roff
        return rva
    off = rva_to_off(export_rva)
    num_funcs = struct.unpack_from('<I', data, off + 20)[0]
    names_rva = struct.unpack_from('<I', data, off + 32)[0]
    names_off = rva_to_off(names_rva)
    found = []
    for i in range(num_funcs):
        name_rva = struct.unpack_from('<I', data, names_off + i * 4)[0]
        name_off = rva_to_off(name_rva)
        name = data[name_off:data.index(b'\x00', name_off)].decode('ascii', errors='replace')
        if 'Steam' in name:
            found.append(name)
    return found

paths = [
    r'C:\Program Files\Sekiro\Artwork_MiniSoundtrack\steam_api64.dll',
    r'C:\Program Files\Sekiro\steam_api64.dll',
]
for path in paths:
    try:
        funcs = check_exports(path)
        size = len(open(path, 'rb').read())
        has_net = 'SteamNetworking' in funcs
        print(f'{path}:')
        print(f'  Size: {size} bytes')
        print(f'  Steam exports: {funcs}')
        print(f'  Has SteamNetworking: {has_net}')
        print()
    except Exception as e:
        print(f'{path}: ERROR - {e}')
