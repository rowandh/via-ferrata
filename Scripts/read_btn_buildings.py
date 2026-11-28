"""Read building footprint polygons from the pinned IGN Mapbox vector tiles."""
import math
import re

import numpy as np

TILE_PATTERN = re.compile(r'btn-(\d+)-(\d+)-(\d+)\.pbf')
BUILDINGS = {'btn0507s_edific': 'building', 'btn0516s_edi_rel': 'religious'}
BTN_CREDIT = 'Obra derivada de BTN Continua CC-BY 4.0 ign.es'


def integer(data, offset):
    value, shift = 0, 0
    while True:
        symbol = data[offset]
        offset += 1
        value |= (symbol & 127) << shift
        if symbol < 128:
            return value, offset
        shift += 7
        if shift > 63:
            raise ValueError('Malformed IGN tile variable-length integer')


def wire_fields(data):
    offset = 0
    while offset < len(data):
        tag, offset = integer(data, offset)
        wire_type = tag & 7
        if wire_type == 0:
            value, offset = integer(data, offset)
        elif wire_type == 2:
            count, offset = integer(data, offset)
            value, offset = data[offset:offset+count], offset+count
        elif wire_type == 1:
            value, offset = data[offset:offset+8], offset+8
        elif wire_type == 5:
            value, offset = data[offset:offset+4], offset+4
        else:
            raise ValueError(f'Unexpected IGN tile wire type {wire_type}')
        yield tag >> 3, value


def rings(raw):
    commands = []
    index = 0
    while index < len(raw):
        value, index = integer(raw, index)
        commands.append(value)
    rings, ring, x, y, i = [], [], 0, 0, 0
    while i < len(commands):
        code, length = commands[i] & 7, commands[i] >> 3
        i += 1
        if code == 7:
            if len(ring) >= 3:
                rings.append(np.asarray(ring, dtype=float))
            ring = []
        elif code in (1, 2):
            for _ in range(length):
                dx, dy = commands[i:i+2]
                i += 2
                x += (dx >> 1) ^ -(dx & 1)
                y += (dy >> 1) ^ -(dy & 1)
                ring.append((x,y))
        else:
            raise ValueError(f'Unexpected IGN tile geometry command {code}')
    if ring:
        raise ValueError('IGN footprint ring lacks ClosePath')
    return rings


def signed_area(ring):
    x, y = ring.T
    return .5 * float(np.sum(x*np.roll(y,-1)-y*np.roll(x,-1)))


def polygon_coordinates(geometry, zoom, row, column, extent):
    polygons = []
    for ring in rings(geometry):
        x,y=(ring / extent + (column,row)).T / (1 << zoom)
        lon,lat=x*360-180,np.rad2deg(np.arctan(np.sinh(math.pi*(1-2*y))))
        coordinates=np.column_stack((lon,lat))
        if signed_area(ring) > 0:
            polygons.append([coordinates])
        elif polygons:
            polygons[-1].append(coordinates)
    return polygons


def read_tile(path):
    zoom,row,column=map(int,TILE_PATTERN.fullmatch(path.name).groups())
    data=path.read_bytes()
    files=[]
    for field, layer in wire_fields(data):
        if field != 3:
            continue
        values=list(wire_fields(layer))
        name=next(v.decode() for k,v in values if k==1)
        if name not in BUILDINGS:
            continue
        extent=next((v for k,v in values if k==5),4096)
        for k,feature in values:
            if k!=2:
                continue
            structure=dict(wire_fields(feature))
            if structure.get(3)!=3 or 4 not in structure:
                continue
            p=polygon_coordinates(structure[4],zoom,row,column,extent)
            for rings in p:
                files.append({'source_kind':BUILDINGS[name],'layer':name,'tile':path.name,'rings':rings})
    return files
