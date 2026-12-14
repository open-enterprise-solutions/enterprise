"""A face the server holds, named by a sheet's cell (webserver/webServer.cpp: the program's fonts/ beside the page,
fonts/fonts.css declaring its faces): the page links the declarations, and the browser fetches a face's file once a cell
is drawn in it - that face's alone, whatever this machine has."""
import unittest
from pathlib import Path

from harness import PageTest, tab

FONTS = Path(__file__).parent.parent.parent / 'fonts'

# What the server would declare for two of its files, under names no machine has.
RULES = ('@font-face { font-family: "Served Face"; src: url("LiberationMono-Regular.ttf"); font-weight: 400; '
         'font-style: normal; }\n'
         '@font-face { font-family: "Unused Face"; src: url("LiberationSerif-Regular.ttf"); font-weight: 400; '
         'font-style: normal; }\n')

DRAWN = """async (sheet) => {
	const { drawSheet } = await import('/pub/src/spreadsheet/sheet.js');
	const table = drawSheet(sheet, { gridLines: true, labels: false, onCell: () => {} });
	document.body.append(table);
	await new Promise(requestAnimationFrame);
	await document.fonts.ready;
	const cell = table.querySelector('td[data-row="0"][data-col="0"]');
	const status = Object.fromEntries([...document.fonts].map((face) => [face.family.replace(/"/g, ''), face.status]));
	return { family: getComputedStyle(cell).fontFamily, status };
}"""


class AServedFace(PageTest):
    def serve_fonts(self, page):
        self.fetched = []

        def font(route):
            name = route.request.url.rsplit('/', 1)[-1]
            self.fetched.append(name)
            route.fulfill(status=200, content_type='font/ttf', body=(FONTS / name).read_bytes())

        page.route('**/pub/fonts/fonts.css', lambda route: route.fulfill(status=200, content_type='text/css',
                                                                          body=RULES))
        page.route('**/pub/fonts/*.ttf', font)

    def test_a_cell_naming_it_is_drawn_in_it_and_only_its_file_is_fetched(self):
        page = self.start({'tabs': [tab()]}, before=self.serve_fonts)
        drawn = page.evaluate(DRAWN, {'styles': [{'font': 'Served Face,90,400,12,70,0'}],
                                      'cells': [{'row': 0, 'col': 0, 'value': '4600000123456', 'style': 0}]})
        self.assertTrue(drawn['family'].startswith('"Served Face"'), drawn['family'])
        self.assertEqual(drawn['status'].get('Served Face'), 'loaded')
        self.assertEqual(drawn['status'].get('Unused Face'), 'unloaded')
        self.assertEqual(self.fetched, ['LiberationMono-Regular.ttf'])


if __name__ == '__main__':
    unittest.main()
