"""A section's page: its own items in one column, what is done in it - to create, to report, to serve - in the next; a block of
these that does not fit under the last begins a column of its own, and a narrow window keeps them one under another."""
import unittest

from harness import PageTest

SECTIONS = 3     # the schema's kind (ibSchema::ibKind::Sections)
LEFT, RIGHT = 1, 2


def block(title, count, column=RIGHT):
    return {'Title': title, 'Column': column, 'NodeChildren': [
        {'Title': f'{title} {number}', 'Item': number, 'Type': 0} for number in range(1, count + 1)]}


def scenario(*blocks):
    return {'schemaKinds': [SECTIONS], 'schemas': {SECTIONS: {'Sections': {'NodeChildren': [
        {'Title': 'Sales', 'Blocks': {'NodeChildren': [block('Sales', 12, LEFT), *blocks]}}]}}}}


class SectionTest(PageTest):
    def blocks(self):
        """Where each block of the open page stands, by its heading."""
        return self.page.evaluate("""() => Object.fromEntries([...document.querySelectorAll('.section-page:popover-open .block')]
            .map((block) => { const box = block.getBoundingClientRect(); return [block.querySelector('h3').textContent, [Math.round(box.left), Math.round(box.top)]]; }))""")

    def open(self, *blocks, **options):
        self.start(scenario(*blocks), **options)
        self.page.locator('.sections .section').first.click()
        self.page.wait_for_selector('.section-page:popover-open')
        return self.blocks()

    def test_the_actions_that_do_not_fit_begin_a_column(self):
        # …whatever the height of a line: four lines of the smaller font Linux draws found room under the two.
        at = self.open(block('Create', 14), block('Reports', 14), block('Service', 14))
        self.assertEqual(at['Create'][1], at['Sales'][1])
        self.assertTrue(at['Service'][0] > at['Create'][0], at)
        self.assertEqual(self.page.evaluate("(() => { const page = document.querySelector('.section-page:popover-open'); return page.scrollHeight - page.clientHeight; })()"), 0)

    def test_the_actions_that_fit_stand_one_under_another(self):
        at = self.open(block('Create', 5), block('Reports', 5))
        self.assertEqual(at['Create'][0], at['Reports'][0])

    def test_a_narrow_window_keeps_one_column(self):
        at = self.open(block('Create', 14), block('Reports', 10), touch=True)
        self.assertEqual(at['Create'][0], at['Reports'][0])

    def test_escape_puts_the_page_away(self):
        self.open(block('Create', 5))
        self.page.keyboard.press('Escape')
        self.page.wait_for_selector('.section-page:popover-open', state='detached')


if __name__ == '__main__':
    unittest.main()
