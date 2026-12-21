# Copyright (C) 2026 Peter Dowdy
# This file is part of FreeFT. See license.txt for details.

"""Minimal reader / writer for the sheets of data/tables.fods (flat ODS XML).

Only the parts FreeFT's loader (src/sys/data_sheet.cpp) cares about are handled:
the first row holds column names, every following row one proto. Rows that are
rewritten lose their cell styles / validations (harmless for the game and for
LibreOffice).
"""

import copy
from lxml import etree

NS = {
    'table': 'urn:oasis:names:tc:opendocument:xmlns:table:1.0',
    'text': 'urn:oasis:names:tc:opendocument:xmlns:text:1.0',
    'office': 'urn:oasis:names:tc:opendocument:xmlns:office:1.0',
}
T = '{%s}' % NS['table']
X = '{%s}' % NS['text']
O = '{%s}' % NS['office']


def _cell_text(cell):
    if cell.get(O + 'value-type') is None:
        return ''
    ps = cell.findall(X + 'p')
    return '\n'.join(''.join(p.itertext()) for p in ps)


def _row_values(row):
    out = []
    for cell in row.findall(T + 'table-cell'):
        n = int(cell.get(T + 'number-columns-repeated', '1'))
        out.extend([_cell_text(cell)] * n)
    return out


def _is_number(v):
    try:
        float(v)
        return v.strip() != '' and v.strip().lower() not in ('nan', 'inf', '-inf')
    except ValueError:
        return False


def _make_cell(value):
    cell = etree.Element(T + 'table-cell')
    if value == '':
        return cell
    if _is_number(value):
        cell.set(O + 'value-type', 'float')
        cell.set(O + 'value', value)
    else:
        cell.set(O + 'value-type', 'string')
    p = etree.SubElement(cell, X + 'p')
    p.text = value
    return cell


class Sheet:
    def __init__(self, table):
        self.table = table
        rows = table.findall(T + 'table-row')
        self.header_row = rows[0]
        self.columns = [c for c in _row_values(rows[0])]
        while self.columns and self.columns[-1] == '':
            self.columns.pop()
        self.rows = {}   # id -> (row element, values dict)
        self.order = []
        id_col = self.columns.index('id')
        for row in rows[1:]:
            vals = _row_values(row)
            if not any(vals):
                continue
            vals = (vals + [''] * len(self.columns))[:len(self.columns)]
            rid = vals[id_col]
            self.rows[rid] = (row, dict(zip(self.columns, vals)))
            self.order.append(rid)
        self.dirty = set()

    def ensure_column(self, name):
        if name not in self.columns:
            self.columns.append(name)
            for rid in self.order:
                self.rows[rid][1].setdefault(name, '')
            self.dirty.update(self.order)
            self.dirty.add('__header__')

    def get(self, rid, col):
        return self.rows[rid][1].get(col, '')

    def set(self, rid, col, value):
        self.ensure_column(col)
        value = '' if value is None else str(value)
        if self.rows[rid][1].get(col, '') != value:
            self.rows[rid][1][col] = value
            self.dirty.add(rid)

    def add_row(self, rid):
        if rid in self.rows:
            return False
        # insert after the last data row
        last = self.rows[self.order[-1]][0]
        row = etree.Element(T + 'table-row')
        last.addnext(row)
        row.tail = last.tail
        self.rows[rid] = (row, {c: '' for c in self.columns})
        self.rows[rid][1]['id'] = rid
        self.order.append(rid)
        self.dirty.add(rid)
        return True

    def _rewrite(self, row, values):
        attrs = dict(row.attrib)
        for child in list(row):
            row.remove(child)
        row.attrib.clear()
        for k, v in attrs.items():
            if k != T + 'number-rows-repeated':
                row.set(k, v)
        # trailing empty cells collapse into one repeated cell, like LibreOffice writes them
        while values and values[-1] == '':
            values = values[:-1]
        cells = [_make_cell(v) for v in values]
        for cell in cells:
            if len(cell):
                cell.text = '\n      '
                cell[0].tail = '\n     '
            cell.tail = '\n     '
            row.append(cell)
        row.text = '\n     '
        if cells:
            cells[-1].tail = '\n    '

    def flush(self):
        if '__header__' in self.dirty:
            self._rewrite(self.header_row, self.columns)
            # keep enough <table:table-column> declarations for the new columns
            cols = self.table.findall(T + 'table-column')
            declared = sum(int(c.get(T + 'number-columns-repeated', '1')) for c in cols)
            if declared < len(self.columns) and cols:
                extra = copy.deepcopy(cols[-1])
                extra.set(T + 'number-columns-repeated', str(len(self.columns) - declared))
                cols[-1].addnext(extra)
        for rid in self.order:
            if rid in self.dirty:
                row, vals = self.rows[rid]
                self._rewrite(row, [vals.get(c, '') for c in self.columns])
        self.dirty.clear()


class Document:
    def __init__(self, path):
        self.path = path
        parser = etree.XMLParser(remove_blank_text=False, huge_tree=True)
        self.tree = etree.parse(path, parser)
        self.sheets = {}

    def sheet(self, name):
        if name not in self.sheets:
            table = self.tree.find('.//table:table[@table:name="%s"]' % name, NS)
            if table is None:
                raise KeyError(name)
            self.sheets[name] = Sheet(table)
        return self.sheets[name]

    def save(self, path=None):
        for s in self.sheets.values():
            s.flush()
        body = etree.tostring(self.tree.getroot(), encoding='UTF-8')
        with open(path or self.path, 'wb') as f:
            f.write(b'<?xml version="1.0" encoding="UTF-8"?>\n\n' + body)
