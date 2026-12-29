"""A form comes whole: nothing on the screen is drawn in steps, and what did not change is not drawn again."""
import unittest

from harness import PageTest, row, tab, table

# Written down on every frame the browser paints: the rows of the form on show, how many forms are on show, the row marked.
WATCH = """() => {
  window.samples = [];
  const sample = () => {
    const forms = [...document.querySelectorAll('.views > oes-clientform')].filter((form) =>
      !form.hidden && getComputedStyle(form).visibility !== 'hidden');
    window.samples.push({
      forms: forms.length,
      rows: forms[0]?.querySelectorAll('.tabulator-tableholder .tabulator-row').length ?? 0,
      marked: forms[0]?.querySelectorAll('.current-row').length ?? 0,
      title: forms[0]?.dataset.control,
    });
    window.sampling = requestAnimationFrame(sample);
  };
  sample();
}"""


class FormArrives(PageTest):
    def test_a_new_form_is_never_on_show_without_its_rows(self):
        opened = {'title': 'Second', 'table': table(rows=[row(n, f'Other {n}') for n in range(1, 4)])}
        page = self.start({'tabs': [tab('First')], 'fetchLatency': 200})
        page.evaluate(WATCH)
        page.evaluate('(tab) => window.fake.open(tab)', opened)
        self.wait_rows(3)
        page.wait_for_timeout(100)
        samples = page.evaluate('window.samples')
        self.assertTrue(samples, 'nothing was sampled')
        self.assertEqual([one for one in samples if one['forms'] == 1 and one['rows'] == 0], [], 'an empty table was on show')
        self.assertEqual([one for one in samples if one['forms'] != 1], [], 'not exactly one form was on show')
        self.assertEqual({one['title'] for one in samples}, {'100', '200'}, 'the first stays, then the second')

    def test_a_new_tab_comes_with_its_form_in_one_frame(self):
        opened = {'title': 'Second', 'table': table(rows=[row(n, f'Other {n}') for n in range(1, 4)])}
        page = self.start({'tabs': [tab('First')], 'fetchLatency': 200})
        page.evaluate("""() => {
          window.apart = [];
          const look = () => {
            const shown = [...document.querySelectorAll('.views > oes-clientform:not([hidden])')].filter((form) =>
              getComputedStyle(form).visibility !== 'hidden')[0]?.dataset.control;
            const selected = document.querySelector('.tabs .tab[aria-selected="true"]')?.textContent.replace('×', '').trim();
            if ((selected === 'Second') !== (shown === '200'))
              window.apart.push([selected, shown]);
            requestAnimationFrame(look);
          };
          look();
        }""")
        page.evaluate('(tab) => window.fake.open(tab)', opened)
        self.wait_rows(3)
        page.wait_for_function("document.querySelectorAll('.tabs .tab').length === 2")
        page.wait_for_timeout(100)
        self.assertEqual(page.evaluate('window.apart'), [], 'the tab and its form were on show apart')

    def test_a_new_form_is_never_on_show_before_its_fields_can_be_seen(self):
        # A component is loaded the first time it is met: the fields of the first form with any came after the form.
        self.serve_late('components/input/input.js', 0.3)
        page = self.start({'tabs': [tab('First')]})
        page.evaluate("""() => {
          window.bare = 0;
          const look = () => {
            for (const form of document.querySelectorAll('.views > oes-clientform:not([hidden])')) {
              const field = form.querySelector('wa-input');
              if (field !== null && getComputedStyle(form).visibility !== 'hidden' && !field.shadowRoot?.querySelector('input'))
                window.bare++;
            }
            requestAnimationFrame(look);
          };
          look();
        }""")
        opened = {'title': 'Second', 'fields': [{'id': 50, 'caption': 'Number', 'text': '1'}], 'table': table()}
        page.evaluate('(tab) => window.fake.open(tab)', opened)
        page.wait_for_function("document.querySelector('.views > oes-clientform:not([hidden]) wa-input')?.shadowRoot?.querySelector('input')")
        page.wait_for_timeout(100)
        self.assertEqual(page.evaluate('window.bare'), 0, 'a form was on show with its fields not drawn')

    def test_a_form_whose_rows_do_not_come_still_comes(self):
        opened = {'title': 'Second', 'table': table(rows=[row(1, 'Slow')])}
        page = self.start({'tabs': [tab('First')]})
        page.evaluate('window.fake.fetchLatency = 3000')
        page.evaluate('(tab) => window.fake.open(tab)', opened)
        page.wait_for_function("document.querySelector('.views > oes-clientform:last-of-type:not(.arriving)')", timeout=2000)

    def test_a_tab_gone_back_to_comes_at_once(self):
        page = self.start({'tabs': [tab('First')]})
        page.evaluate("(tab) => window.fake.open(tab)", {'title': 'Second', 'table': table()})
        self.wait_rows(5)
        page.wait_for_function("document.querySelectorAll('.tabs .tab').length === 2")
        page.evaluate('window.fake.fetchLatency = 3000')
        page.locator('.tabs .tab', has_text='First').click()
        page.wait_for_function("document.querySelector('.views > oes-clientform:not([hidden])').dataset.control === '100'",
                               timeout=500)


class WhatDidNotChange(PageTest):
    def test_the_tabs_are_not_drawn_anew_by_a_frame(self):
        page = self.start({'tabs': [tab('First')]})
        page.evaluate("window.firstTab = document.querySelector('.tabs .tab')")
        page.evaluate('window.fake.push()')
        page.wait_for_timeout(100)
        self.assertTrue(page.evaluate("window.firstTab === document.querySelector('.tabs .tab') && window.firstTab.isConnected"))

    def test_a_new_tab_leaves_the_buttons_of_the_others(self):
        page = self.start({'tabs': [tab('First')]})
        page.evaluate("window.firstTab = document.querySelector('.tabs .tab')")
        page.evaluate("(tab) => window.fake.open(tab)", {'title': 'Second', 'table': table()})
        page.wait_for_function("document.querySelectorAll('.tabs .tab').length === 2")
        self.assertTrue(page.evaluate("window.firstTab === document.querySelector('.tabs .tab')"))
        self.assertEqual(page.locator('.tabs .tab[aria-selected="true"]').inner_text().replace('×', '').strip(), 'Second')

    def test_rows_read_anew_keep_the_cursor_on_every_frame(self):
        page = self.start({'tabs': [tab('First', currentRow=2)]})
        self.row('Item 2').wait_for()
        page.wait_for_function("document.querySelectorAll('.current-row').length === 1")
        page.evaluate(WATCH)
        page.evaluate("""() => { const table = window.fake.tab().table; table.version = 2; table.rows[0].cells['2'] = 'Changed'; window.fake.push(); }""")
        page.wait_for_function("document.querySelector('.tabulator-row').textContent.includes('Changed')", timeout=3000)
        page.wait_for_timeout(100)
        samples = page.evaluate('window.samples')
        self.assertEqual([one for one in samples if one['marked'] != 1], [], 'a frame was painted with no row under the cursor')
        self.assertEqual([one for one in samples if one['rows'] == 0], [], 'a frame was painted with no rows')


class ATableThatCannotBeDrawn(PageTest):
    """What cannot be drawn is told as an error of the page's, and keeps nothing out of sight: its tab comes up all the same."""

    def test_its_tab_comes_up(self):
        page = self.start({'tabs': [tab('First')]})
        page.evaluate("() => { customElements.get('oes-table').prototype.drawColumns = () => Promise.reject(new Error('no columns')); }")
        page.evaluate("(tab) => window.fake.open(tab)", {'title': 'Second', 'table': table()})
        page.wait_for_function("document.querySelector('.tab[aria-selected=\"true\"]')?.textContent.includes('Second')")
        page.wait_for_function("document.querySelector('.views > :not([hidden])')?.classList.contains('arriving') === false")
        self.assertTrue(any('no columns' in one for one in self.errors), self.errors)
        self.errors.clear()


if __name__ == '__main__':
    unittest.main()
