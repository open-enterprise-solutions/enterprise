"""A static, one control whose View says what it shows: a Text, its caption, its lines broken where the text breaks them;
a Line, one pixel across the width it is given - or down, one pixel wide; a Picture, by its id, whole in the size it is given."""
import unittest

from harness import PageTest, table
from test_button import png

# What a static shows (ibProtocol::ibForm::ibProperty::ibStaticView).
TEXT, LINE, PICTURE = 0, 1, 2
# A line's orientation (wxHORIZONTAL, wxVERTICAL) - and, placed as its kind is (Auto), the axis the server says it takes
# the room along (its State's Stretch): a text takes none.
HORIZONTAL, VERTICAL = 4, 8


def scenario(*controls):
    return {'tabs': [{'title': 'Panel', 'controls': list(controls), 'table': table()}]}


BOX = "(element) => { const box = element.getBoundingClientRect(); return [box.width, box.height]; }"


class AStatic(PageTest):
    def test_a_text_shows_its_caption_line_by_line(self):
        page = self.start(scenario({'NodeType': 'Static', 'View': TEXT, 'ControlId': 901,
                                    'State': {'Caption': 'Totals\nper month', 'Visible': True}}))
        page.wait_for_selector('oes-static[view="text"]')
        self.assertEqual(page.locator('oes-static[view="text"]').inner_text(), 'Totals\nper month')

    def test_a_line_runs_across_the_width_it_is_given(self):
        page = self.start(scenario({'NodeType': 'Static', 'View': LINE, 'ControlId': 902, 'Orient': HORIZONTAL,
                                    'State': {'Visible': True, 'Stretch': HORIZONTAL}}))
        page.wait_for_selector('oes-static[view="line"]')
        line = page.locator('oes-static[view="line"]')
        self.assertEqual(line.get_attribute('orient'), 'horizontal')
        width, height = line.evaluate(BOX)
        self.assertEqual(height, 1)
        self.assertGreater(width, 100)
        self.assertEqual(line.inner_text(), '')

    def test_a_vertical_line_is_one_pixel_wide(self):
        page = self.start(scenario({'NodeType': 'Static', 'View': LINE, 'ControlId': 903, 'Orient': VERTICAL,
                                    'State': {'Visible': True, 'Stretch': VERTICAL}}))
        page.wait_for_selector('oes-static[view="line"]')
        line = page.locator('oes-static[view="line"]')
        self.assertEqual(line.get_attribute('orient'), 'vertical')
        width, _ = line.evaluate(BOX)
        self.assertEqual(width, 1)


    def test_a_picture_fills_the_size_its_author_gave_it(self):
        page = self.start({**scenario({'NodeType': 'Static', 'View': PICTURE, 'ControlId': 904, 'MinimumSize': '64,48',
                                       'State': {'Visible': True, 'Picture': '7'}}), 'pictures': [{'id': 7, 'png': png()}]})
        page.wait_for_function("() => document.querySelector('oes-static[view=\"picture\"] img')?.naturalWidth === 1")
        width, height = page.locator('oes-static[view="picture"] img').evaluate(BOX)
        self.assertGreaterEqual(width, 64)
        self.assertGreaterEqual(height, 48)
        # None any more: the place stays and shows nothing.
        page.evaluate("() => { delete window.fake.tab().controls[0].State.Picture; window.fake.push(); }")
        page.wait_for_function("() => !document.querySelector('oes-static[view=\"picture\"] img').hasAttribute('src')")


if __name__ == '__main__':
    unittest.main()
