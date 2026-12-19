#!/usr/bin/env python3
"""将 Intel HEX 文件转换为扁平二进制，供 offline_flash.program() 使用。

处理 type-00（数据）和 type-04（扩展线性地址）记录。空隙用 0xFF 填充，
末尾补齐到 4 字节边界。打印地址范围，并将原始镜像写入 <out>
（基址 == 最低地址）。
"""
import sys

def parse(path):
    base = 0
    spans = {}          # 地址 -> bytearray
    min_addr = None
    max_addr = None
    with open(path, 'r') as f:
        for lineno, line in enumerate(f, 1):
            line = line.strip()
            if not line or line[0] != ':':
                continue
            data = bytes.fromhex(line[1:])
            count = data[0]
            addr16 = (data[1] << 8) | data[2]
            rectype = data[3]
            payload = data[4:4 + count]
            if rectype == 0x00:
                addr = base + addr16
                spans[addr] = payload
                if min_addr is None or addr < min_addr:
                    min_addr = addr
                end = addr + len(payload)
                if max_addr is None or end > max_addr:
                    max_addr = end
            elif rectype == 0x01:
                break
            elif rectype == 0x02:
                base = ((payload[0] << 8) | payload[1]) << 4
            elif rectype == 0x04:
                base = ((payload[0] << 8) | payload[1]) << 16
            elif rectype == 0x03 or rectype == 0x05:
                pass
    return min_addr, max_addr, spans

def main(hexpath, outpath):
    min_addr, max_addr, spans = parse(hexpath)
    if min_addr is None:
        print('no data records')
        return 1
    size = max_addr - min_addr
    size = (size + 3) & ~3           # 补齐到 4 字节边界
    img = bytearray([0xFF]) * size
    for addr, payload in spans.items():
        off = addr - min_addr
        img[off:off + len(payload)] = payload
    with open(outpath, 'wb') as f:
        f.write(img)
    print(f'base=0x{min_addr:08X} end=0x{max_addr:08X} size={size} bytes -> {outpath}')
    return 0

if __name__ == '__main__':
    sys.exit(main(sys.argv[1], sys.argv[2]))
