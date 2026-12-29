"""Keys pressed while the server answers are held and pressed in their order after it, as the desktop's are (typeAhead.js):
a code scanned after another stood behind the first in the field, and letters typed after Insert went nowhere (2026-12-29)."""
import unittest

from harness import NAME, PageTest, row, table

# The events (ibProtocol::ibEvent::ibKind).
PRESS, CHANGE = 3, 5
CODE, NEXT, PAY = 60, 61, 62


def field(control_id, caption, text=''):
    return {'NodeType': 'Field', 'ControlId': control_id, 'State': {'Caption': caption, 'Text': text}}


def till(latency=300, **extra):
    """A till: a scanner's field its handler empties, a field beside it, a button; every answer late."""
    button = {'NodeType': 'Button', 'ControlId': PAY, 'State': {'Caption': 'Pay', 'Representation': 3, 'Visible': True, 'Enabled': True}}
    return {'tabs': [{'title': 'Till', 'controls': [field(CODE, 'Code'), field(NEXT, 'Next'), button], 'table': table()}],
            'latency': latency, 'fetchLatency': 0, 'loginLatency': 0, 'onChange': {CODE: {'Text': ''}}, **extra}


class TypedAhead(PageTest):
    def into(self, control_id):
        self.input = self.page.locator(f'[data-control="{control_id}"] input')
        self.input.click()

    def press(self, *keys):
        for key in keys:
            self.page.keyboard.press(key)

    def texts(self, count):
        self.page.wait_for_function(f'window.fake.events({CHANGE}).length === {count}')
        return [one['Args']['Text'] for one in self.sent(CHANGE)]

    def settled(self):
        self.page.wait_for_function('window.fake.calls.length > 0')
        self.page.wait_for_timeout(700)

    def test_codes_scanned_one_after_another_each_come(self):
        page = self.start(till())
        self.into(CODE)
        page.keyboard.type('A1\nB2\nC3\n')
        self.assertEqual(self.texts(3), ['A1', 'B2', 'C3'])
        self.settled()
        self.assertEqual(self.input.input_value(), '')

    def test_a_text_put_in_with_no_key_is_held_too(self):
        page = self.start(till())
        self.into(CODE)
        for code in ('Ж1', 'Ї2'):
            page.keyboard.insert_text(code)
            page.keyboard.press('Enter')
        self.assertEqual(self.texts(2), ['Ж1', 'Ї2'])

    def test_a_line_added_is_typed_in_at_once(self):
        lines = table(rows=[row(1, 'Bolt', read_only=False), row(2, 'Nut', read_only=False)], selection=1,
                      contextMenu=[{'Id': 1, 'Caption': 'Add', 'Enabled': True, 'Shortcut': 'Insert'}])
        page = self.start({'tabs': [{'title': 'Sale', 'table': lines}], 'latency': 300, 'loginLatency': 0,
                           'adds': {'id': 1, 'row': row(3, '', read_only=False), 'column': NAME}})
        self.row('Nut').locator('.tabulator-cell').first.click()
        page.wait_for_timeout(600)
        self.press('Insert')
        page.keyboard.type('Screw\n')
        self.assertEqual(self.texts(1), ['Screw'])
        self.assertEqual(self.sent(CHANGE)[0]['Args']['Row'], 3)

    def test_a_code_scanned_right_after_a_button_is_whole(self):
        """The button's answer takes the person into the field again, what stands in it taken whole: typed on, half a code went."""
        page = self.start(till(latency=600, onPress={PAY: {'Caption': 'Paid'}}))
        page.evaluate("""([press, code]) => { const event = window.fake.event.bind(window.fake); window.fake.event = (params) => {
            const tab = window.fake.tab(); if (params.Event === press) tab.state = { ActiveControl: code, ActiveVersion: 1 };
            return event(params); }; }""", [PRESS, CODE])
        page.locator(f'[data-control="{PAY}"] wa-button').click()
        self.into(CODE)
        page.keyboard.type('A1B2C3D4', delay=200)
        self.press('Enter')
        self.assertEqual(self.texts(1), ['A1B2C3D4'])

    def test_the_field_gone_on_to_is_typed_in_at_once(self):
        page = self.start(till(latency=1500))
        self.into(CODE)
        page.keyboard.type('A1')
        self.press('Tab', 'B')
        self.assertEqual(page.locator(f'[data-control="{NEXT}"] input').input_value(), 'B')

    def test_the_keys_do_what_they_do_in_a_text(self):
        page = self.start(till())
        self.into(CODE)
        page.keyboard.type('A1\nabc')
        self.press('ArrowLeft', 'Backspace', 'x', 'Home', 'Delete', 'End', 'd', 'Shift+ArrowLeft', 'e', 'Enter')
        self.assertEqual(self.texts(2)[1], 'xce')
        self.press('Control+a')   # …and of a combination: the text taken whole, written over
        page.keyboard.type('B2')
        self.press('Tab', 'C')
        self.assertEqual(self.texts(3)[2], 'B2')
        self.settled()
        self.assertEqual(page.locator(f'[data-control="{NEXT}"] input').input_value(), 'C')

    def ask_when_paid(self):
        self.page.evaluate("""(press) => { const event = window.fake.event.bind(window.fake); window.fake.event = (params) => {
            if (params.Event === press) window.fake.request = { Id: 90, Kind: 1, Caption: 'Pay', Text: 'Pay it?', Style: 0x0A };
            return event(params); }; }""", PRESS)

    def test_a_question_is_not_answered_by_what_was_typed_before_it(self):
        page = self.start(till())
        self.ask_when_paid()
        page.locator(f'[data-control="{PAY}"] wa-button').click()
        self.press('Enter', 'Enter')
        page.wait_for_selector('wa-dialog[open]', state='attached')
        page.wait_for_timeout(700)
        self.assertEqual(page.locator('wa-dialog[open]').count(), 1)
        self.assertEqual(page.evaluate("window.fake.calls.filter((call) => call.method === 'respond').length"), 0)

    def test_a_second_enter_at_a_question_presses_nothing_under_it(self):
        page = self.start(till())
        self.ask_when_paid()
        page.locator(f'[data-control="{PAY}"] wa-button').click()
        page.wait_for_selector('wa-dialog[open]', state='attached')
        page.wait_for_timeout(300)
        self.press('Enter', 'Enter', 'Enter')
        page.wait_for_function("document.querySelector('wa-dialog[open]') === null")
        page.wait_for_timeout(900)
        self.assertEqual(len(self.sent(PRESS)), 1, 'the button the question was asked by is not pressed again')

    def test_a_frame_that_cannot_be_drawn_holds_no_keyboard(self):
        page = self.start(till())
        page.evaluate("window.fake.tabs[0].controls[1].State.Mask = {}")   # no mask at all: the field cannot be drawn by it
        self.into(CODE)
        page.keyboard.type('A1\nB2\n')
        self.assertEqual(self.texts(2), ['A1', 'B2'])
        self.errors.clear()

    def test_escape_lets_what_was_typed_ahead_go(self):
        page = self.start(till())
        self.into(CODE)
        tabs = page.locator('.tab').count()
        page.keyboard.type('A1\nB2')
        self.press('Escape')
        self.settled()
        self.assertEqual(self.input.input_value(), '')
        self.assertEqual(page.locator('.tab').count(), tabs, 'the tab stays: Escape was for the keys')
        page.keyboard.type('C3\n')
        self.assertEqual(self.texts(2), ['A1', 'C3'])

    def test_the_browsers_keys_stay_the_browsers(self):
        page = self.start(till(latency=1500))
        self.into(CODE)
        page.evaluate("document.addEventListener('keydown', (event) => { (window.passed ??= []).push(event.code); event.preventDefault(); })")
        page.keyboard.type('A1\n')
        page.evaluate("window.passed = []")
        self.press('F5', 'Control+r', 'Control+s', 'b')
        self.assertEqual(page.evaluate('window.passed').count('F5'), 1)
        self.assertEqual([one for one in page.evaluate('window.passed') if one not in ('ControlLeft',)], ['F5', 'KeyR'])


if __name__ == '__main__':
    unittest.main()
