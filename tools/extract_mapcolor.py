#!/usr/bin/env python3
"""从 Minecraft 客户端 jar 提取 MapColor 数据，生成 MapColorData.h。

用法:
    python3 tools/extract_mapcolor.py <client.jar> [vineflower.jar]

依赖:
    - Python 3
    - Java（运行 Vineflower）
    - Vineflower 反编译器（https://repo1.maven.org/maven2/org/vineflower/vineflower/1.11.0/vineflower-1.11.0.jar）
      可通过第 2 个参数传入，或放在与脚本同目录。
"""
import json
import os
import re
import subprocess
import sys
import tempfile
import zipfile


def extract_colors(mapcolor_java):
    name_to_idx = {}
    idx_to_hex = {}
    for m in re.finditer(r'public static final MapColor (\w+) = new MapColor\((\d+), (\d+)\)',
                         mapcolor_java):
        name, idx, val = m.group(1), int(m.group(2)), int(m.group(3))
        name_to_idx[name] = idx
        idx_to_hex[idx] = f"0xFF{val:06X}"
    return name_to_idx, idx_to_hex


def resolve_color(text):
    m = re.search(r'\.mapColor\(MapColor\.(\w+)\)', text)
    if m:
        return m.group(1)
    m = re.search(r'logProperties\(MapColor\.(\w+)', text)
    if m:
        return m.group(1)
    if 'leavesProperties(' in text:
        return 'PLANT'
    m = re.search(r'netherStemProperties\(MapColor\.(\w+)', text)
    if m:
        return m.group(1)
    m = re.search(r'waterloggedMapColor\(MapColor\.(\w+)', text)
    if m:
        return m.group(1)
    m = re.search(r'shulkerBoxProperties\(MapColor\.(\w+)', text)
    if m:
        return m.group(1)
    m = re.search(r'candleProperties\(MapColor\.(\w+)', text)
    if m:
        return m.group(1)
    if re.search(r'\w+_PLANKS\.defaultMapColor\(\)', text):
        return 'WOOD'
    if '.mapColor(' in text and 'COPPER' in text and 'MapColor.' not in text:
        return 'COLOR_ORANGE'
    return None


def extract_blocks(blocks_java, name_to_idx):
    lines = blocks_java.split('\n')
    block_colors = {}
    cur = None
    buf = []
    for line in lines:
        if 'register(' in line:
            cur = {'id': None}
            buf = []
        if cur is not None:
            buf.append(line)
            if cur['id'] is None:
                m = re.search(r'(?:BlockItemIds|BlockIds)\.(\w+)', line)
                if m:
                    cur['id'] = m.group(1).lower()
                else:
                    m = re.search(r'"([a-z][a-z0-9_]*)"', line)
                    if m:
                        cur['id'] = m.group(1)
            if re.search(r'\);\s*$', line.strip()):
                color = resolve_color('\n'.join(buf))
                if cur['id'] and color and color in name_to_idx:
                    block_colors[cur['id']] = name_to_idx[color]
                cur = None

    # 染色方块家族（16 色）。
    dye_names = ['white', 'orange', 'magenta', 'light_blue', 'yellow', 'lime', 'pink',
                 'gray', 'light_gray', 'cyan', 'purple', 'blue', 'brown', 'green', 'red', 'black']
    dye_colors = ['SNOW', 'COLOR_ORANGE', 'COLOR_MAGENTA', 'COLOR_LIGHT_BLUE', 'COLOR_YELLOW',
                  'COLOR_LIGHT_GREEN', 'COLOR_PINK', 'COLOR_GRAY', 'COLOR_LIGHT_GRAY',
                  'COLOR_CYAN', 'COLOR_PURPLE', 'COLOR_BLUE', 'COLOR_BROWN', 'COLOR_GREEN',
                  'COLOR_RED', 'COLOR_BLACK']
    families = ['wool', 'carpet', 'terracotta', 'concrete', 'concrete_powder',
                'glazed_terracotta', 'stained_glass', 'stained_glass_pane', 'bed', 'banner',
                'wall_banner', 'shulker_box', 'candle']
    for dn, dc in zip(dye_names, dye_colors):
        idx = name_to_idx[dc]
        for fam in families:
            block_colors[f"{dn}_{fam}"] = idx
    return block_colors


def generate_header(idx_to_hex, block_colors):
    out = []
    out.append('#pragma once')
    out.append('')
    out.append('#include <array>')
    out.append('#include <cstdint>')
    out.append('#include <string>')
    out.append('#include <unordered_map>')
    out.append('')
    out.append('// 自动生成：来自 Minecraft 客户端 jar 的 MapColor 数据。请勿手改。')
    out.append('namespace mcvc {')
    out.append('')
    out.append('// MapColor 基础色表（62 色，索引 0..61；0 = NONE 表示透明跳过）。')
    out.append('inline constexpr std::array<uint32_t, 62> kMapBaseColors = {')
    for idx in range(62):
        out.append(f"    {idx_to_hex.get(idx, '0xFF000000')},")
    out.append('};')
    out.append('')
    out.append('// 方块 id -> 基础色索引。缺省视为 0（NONE，透明跳过，与游戏默认一致）。')
    out.append('inline const std::unordered_map<std::string, uint8_t> kBlockMapColor = {')
    for k in sorted(block_colors):
        out.append(f'    {{"{k}", {block_colors[k]}}},')
    out.append('};')
    out.append('')
    out.append('} // namespace mcvc')
    return '\n'.join(out) + '\n'


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        sys.exit(1)
    jar = sys.argv[1]
    vf = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(__file__), 'vineflower.jar')

    with tempfile.TemporaryDirectory() as tmp:
        # 1. 解压 net/minecraft 类。
        extracted = os.path.join(tmp, 'classes')
        with zipfile.ZipFile(jar) as z:
            for name in z.namelist():
                if name.startswith('net/minecraft/') and name.endswith('.class'):
                    z.extract(name, extracted)
        # 2. Vineflower 反编译。
        decomp = os.path.join(tmp, 'decomp')
        subprocess.run(['java', '-jar', vf, extracted, decomp], check=True)
        # 3. 解析生成。
        mapcolor_java = open(os.path.join(decomp, 'net/minecraft/world/level/material/MapColor.java')).read()
        blocks_java = open(os.path.join(decomp, 'net/minecraft/world/level/block/Blocks.java')).read()
        name_to_idx, idx_to_hex = extract_colors(mapcolor_java)
        block_colors = extract_blocks(blocks_java, name_to_idx)
        header = generate_header(idx_to_hex, block_colors)
        out_path = os.path.join(os.path.dirname(__file__), '..', 'src', 'mapviewer', 'MapColorData.h')
        with open(out_path, 'w') as f:
            f.write(header)
        print(f"生成 {os.path.abspath(out_path)}：{len(block_colors)} 个方块映射")


if __name__ == '__main__':
    main()
