"""The page has one table (src/table/table.js), and whoever shows rows of its own gives them to it (rowsTable.js): a list, a
hierarchy, a tree. One drawn beside it has to learn everything anew - the keys, the widths, the cell's field - and never
does (Max, 2026-12-27). A spreadsheet is a sheet of paper, not a table of rows."""
import pathlib
import re
import unittest

SOURCES = pathlib.Path(__file__).resolve().parents[2] / 'src/engine/webserver/www/src'
OWN = re.compile(r"""createElement\(['"](table|wa-tree)['"]\)|new Tabulator|['"]role['"],\s*['"](grid|tree|listbox)['"]""")
ALLOWED = {'table/table.js', 'spreadsheet/sheet.js'}


class OneTable(unittest.TestCase):
    def test_nobody_draws_a_table_or_a_tree_of_its_own(self):
        own = [f'{path.relative_to(SOURCES).as_posix()}: {found.group(0)}'
               for path in sorted(SOURCES.rglob('*.js')) if path.relative_to(SOURCES).as_posix() not in ALLOWED
               for found in OWN.finditer(path.read_text(encoding='utf-8'))]
        self.assertEqual(own, [], 'rows of the page go to RowsTable (src/table/rowsTable.js)')


if __name__ == '__main__':
    unittest.main()
