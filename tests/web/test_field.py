"""The field — one control, drawn with the widget its View is (docs/private/form-field.md): typed into, on or off, shown,
one of its items picked, how far a number has come, a number moved between two ends. A new View draws the field anew;
what was being typed is let go with the old one."""
import unittest

from harness import PageTest, tab
from test_button import png

# What a field is for (ibProtocol::ibForm::ibProperty::ibFieldView) and the events it sends (ibEvent::ibKind).
INPUT, FLAG, LABEL, SWITCH, GAUGE, SLIDER, PICTURE = 0, 1, 2, 3, 4, 5, 6
CHANGE, TOGGLE = 5, 9
SELECT, OPEN, CLEAR = 6, 7, 8
FIELD = 80
# A switch's items, one of them long.
PAPERS = ('Invoice', 'Invoice with a stamp and a signature', 'Act', 'Waybill', 'Order', 'Receipt', 'Tax invoice',
          'Price list', 'Label', 'Contract')


def field(view, control=FIELD, **state):
    return {'NodeType': 'Field', 'ControlId': control, 'View': view, 'TitleLocation': 1,
            'State': {'Caption': 'Counterparty', **state}}


def items(*captions, selected=None):
    """A switch's State.Choices: an item each, its Caption, Selected on the chosen one."""
    return {'NodeChildren': [{'Caption': caption, **({'Selected': True} if place == selected else {})}
                             for place, caption in enumerate(captions)]}


def field_tab(*controls):
    return {**tab('Form'), 'controls': list(controls)}


class Field(PageTest):
    def at(self, control, inside=''):
        return self.page.locator(f'oes-field[data-control="{control}"] {inside}'.strip())

    def switch_view(self, view, **state):
        """The server's field turned into another view — its module set View — and the page told."""
        self.page.evaluate("""([view, state]) => { const control = window.fake.tab().controls[0];
            control.View = view; control.State = {Caption: 'Counterparty', ...state}; window.fake.push(); }""", [view, state])

    def test_each_view_draws_its_widget(self):
        self.start({'tabs': [field_tab(field(INPUT, 81, Text='Acme'), field(FLAG, 82, Checked=True),
                                       field(LABEL, 83, Text='Paid'),
                                       field(SWITCH, 84, Choices=items('Cash', 'Card', selected=1)))]})
        self.assertEqual(self.at(81, 'wa-input input').input_value(), 'Acme')
        self.assertTrue(self.at(82, 'wa-checkbox').evaluate('(box) => box.checked'))
        self.assertEqual(self.at(83, '.text').text_content(), 'Paid')
        self.assertEqual(self.at(84, 'wa-radio').count(), 2)
        self.assertEqual(self.at(84, 'wa-radio-group').evaluate('(group) => group.value'), '1')
        for control in (81, 82, 83, 84):
            self.assertEqual(self.at(control, '.caption').text_content(), 'Counterparty', 'the caption is the field\'s')

    def test_a_new_view_builds_the_field_anew(self):
        self.start({'tabs': [field_tab(field(INPUT, Text='Acme'))]})
        self.at(FIELD, 'wa-input').wait_for()
        self.switch_view(FLAG, Checked=True)
        self.at(FIELD, 'wa-checkbox').wait_for()
        self.assertEqual(self.at(FIELD, 'wa-input').count(), 0, 'the input went with its view')

    def taken_to(self, control, version):
        """The form's State as code that takes the person into a control leaves it (ThisForm.CurrentItem)."""
        self.page.evaluate("""([control, version]) => { window.fake.tab().state = {ActiveControl: control, ActiveVersion: version};
            window.fake.push(); }""", [control, version])
        self.page.wait_for_timeout(200)
        return self.page.evaluate("document.activeElement?.closest('oes-field')?.dataset.control")

    def test_code_takes_the_person_into_a_field_once(self):
        self.start({'tabs': [field_tab(field(INPUT, 81, Text='4820000000017'), field(INPUT, 82, Text='2'))]})
        self.at(82, 'wa-input').wait_for()
        self.assertEqual(self.taken_to(81, 1), '81')
        self.at(82, 'wa-input').click()
        self.assertEqual(self.taken_to(81, 1), '82', 'said once: the person has gone on')
        self.assertEqual(self.taken_to(81, 2), '81', 'said anew, though the control is the same')

    def focused(self):
        return self.page.wait_for_function("document.activeElement?.closest('oes-field')?.dataset.control").json_value()

    def test_a_form_begins_in_its_first_field_that_takes_the_focus(self):
        self.start({'tabs': [field_tab(field(INPUT, 81, Enabled=False), field(INPUT, 82), field(INPUT, 83))]})
        self.assertEqual(self.focused(), '82')

    def test_a_form_begins_where_its_code_says(self):
        self.start({'tabs': [{**field_tab(field(INPUT, 81), field(INPUT, 82)),
                              'state': {'ActiveControl': 82, 'ActiveVersion': 1}}]})
        self.assertEqual(self.focused(), '82')

    def test_a_tab_gone_back_to_has_the_focus_where_it_was(self):
        page = self.start({'tabs': [field_tab(field(INPUT, 81), field(INPUT, 82)), field_tab(field(INPUT, 91))]})
        self.at(82, 'wa-input').click()
        page.locator('.tabs .tab').nth(1).click()
        page.wait_for_function("document.activeElement?.closest('oes-field')?.dataset.control === '91'")
        page.locator('.tabs .tab').nth(0).click()
        page.wait_for_function("document.activeElement?.closest('oes-field')?.dataset.control === '82'")

    def test_a_switch_sends_change_with_the_items_place(self):
        page = self.start({'tabs': [field_tab(field(SWITCH, Choices=items('Cash', 'Card', 'Credit')))]})
        self.at(FIELD, 'wa-radio').nth(2).click()
        page.wait_for_function('(kind) => window.fake.events(kind).length === 1', arg=CHANGE)
        self.assertEqual(self.sent(CHANGE)[0]['Args'], {'Member': 2})

    def radios(self):
        """Where a switch's items stand: each its left, right, top and bottom."""
        return self.at(FIELD, 'wa-radio').evaluate_all(
            """(radios) => radios.map((radio) => radio.getBoundingClientRect())
                .map((box) => [box.left, box.right, box.top, box.bottom])""")

    def test_a_switch_stands_in_its_columns(self):
        page = self.start({'tabs': [field_tab(field(SWITCH, Choices=items(*PAPERS)))]})
        self.at(FIELD, 'wa-radio').first.wait_for()

        def in_columns(columns):
            page.evaluate('(columns) => { window.fake.tab().controls[0].ColumnsCount = columns; window.fake.push(); }', columns)
            page.wait_for_function("(columns) => document.querySelector('wa-radio-group').matches('.columns') === columns > 0",
                                   arg=columns)
            page.wait_for_timeout(100)
            return self.radios()

        row = self.radios()
        self.assertEqual(len({top for _, _, top, _ in row}), 1, 'none given: all in one row')
        for columns in (1, 3):
            placed = in_columns(columns)
            lefts = [placed[place][0] for place in range(columns)]
            self.assertEqual(lefts, sorted(set(lefts)), 'filled row by row, left to right')
            for place, (left, _, top, _) in enumerate(placed):
                self.assertAlmostEqual(left, lefts[place % columns], delta=0.5,
                                       msg=f'{PAPERS[place]}: its column of {columns} is straight')
                self.assertAlmostEqual(top, placed[place - place % columns][2], delta=0.5, msg=f'{PAPERS[place]}: its row is level')
                if place >= columns:
                    _, _, above, bottom = placed[place - columns]
                    self.assertGreater(top - bottom, (bottom - above) / 3, f'{PAPERS[place]}: clear of the row above')
        self.assertEqual(in_columns(100), in_columns(len(PAPERS)), 'the columns nothing stands in take no room')
        self.assertEqual(in_columns(0), row, 'none again: the row')

    def test_a_switch_s_columns_fit_a_phone(self):
        page = self.start({'tabs': [field_tab({**field(SWITCH, Choices=items(*PAPERS)), 'ColumnsCount': 3})]}, touch=True)
        self.at(FIELD, 'wa-radio').first.wait_for()
        page.wait_for_timeout(100)
        width = page.viewport_size['width']
        for caption, (left, right, _, _) in zip(PAPERS, self.radios()):
            self.assertTrue(0 <= left < right <= width, f'{caption} stands on the screen: {left} to {right} of {width}')

    def test_a_flag_sends_toggle(self):
        page = self.start({'tabs': [field_tab(field(FLAG, Checked=False))]})
        self.at(FIELD, 'wa-checkbox').click()
        page.wait_for_function('(kind) => window.fake.events(kind).length === 1', arg=TOGGLE)
        self.assertEqual(self.sent(TOGGLE)[0]['Args'], {'Checked': True})

    def test_a_gauge_fills_to_its_share_of_the_range(self):
        self.start({'tabs': [field_tab({**field(GAUGE, Position=30), 'Range': 60})]})
        fill = self.at(FIELD, '.gauge .fill')
        fill.wait_for()
        self.assertEqual(fill.evaluate("(fill) => fill.style.getPropertyValue('--oes-gauge-share')"), '50%')

    def test_a_slider_sends_change_where_it_is_let_go(self):
        page = self.start({'tabs': [field_tab({**field(SLIDER, Position=10), 'MinValue': 0, 'MaxValue': 40})]})
        slider = self.at(FIELD, 'wa-slider')
        slider.wait_for()
        self.assertEqual(slider.evaluate('(slider) => slider.value'), 10)
        # The slider's own focus(), as Tab gives it: Playwright's locator.focus() lands outside it, and the key goes
        # nowhere.
        slider.evaluate('(slider) => slider.focus()')
        page.keyboard.press('End')
        page.wait_for_function('(kind) => window.fake.events(kind).length === 1', arg=CHANGE)
        self.assertEqual(self.sent(CHANGE)[0]['Args'], {'Position': 40})

    def test_a_picture_is_its_file_over_its_name(self):
        # The file's own bytes in the State, as a sheet's drawing comes: no id of a picture, nothing asked for.
        page = self.start({'tabs': [field_tab(field(PICTURE))]})
        shown = '(all) => all.map((one) => one.title)'
        buttons = self.at(FIELD, '.side-button:not([hidden])')
        buttons.first.wait_for()
        self.assertEqual(buttons.evaluate_all(shown), ['Select'], 'none there: one is chosen, nothing to save or take out')
        self.assertIsNone(self.at(FIELD, 'img').first.get_attribute('src'))
        page.evaluate("""(bytes) => { window.fake.tab().controls[0].State = {Caption: 'Photo', Text: 'cup.png',
            Picture: Uint8Array.from(bytes)}; window.fake.push(); }""", png())
        page.wait_for_function("() => document.querySelector('oes-field .picture img').naturalWidth === 1")
        self.assertEqual(self.at(FIELD, 'wa-input input').input_value(), 'cup.png')
        self.assertEqual(buttons.evaluate_all(shown), ['Select', 'Clear', 'Open'], 'in the order the desktop stands them')
        for place, kind in enumerate((SELECT, CLEAR, OPEN)):
            buttons.nth(place).click()
            page.wait_for_function('(kind) => window.fake.events(kind).length === 1', arg=kind)
        page.evaluate("() => { window.fake.tab().controls[0].State.ReadOnly = true; window.fake.push(); }")
        page.wait_for_function("() => document.querySelectorAll('oes-field .side-button:not([hidden])').length === 1")
        self.assertEqual(buttons.evaluate_all(shown), ['Open'], 'not to be written, it is still saved')

    def test_a_picture_with_none_in_it_shows_its_place(self):
        self.start({'tabs': [field_tab(field(PICTURE))]})
        place = self.at(FIELD, '.place')
        place.wait_for()
        self.assertGreater(place.bounding_box()['height'], 90)
        self.assertEqual(place.evaluate('(place) => getComputedStyle(place).borderTopWidth'), '1px')
        button = self.at(FIELD, '.side-button:not([hidden])').first.bounding_box()
        name = self.at(FIELD, 'wa-input').first.bounding_box()
        self.assertTrue(name['x'] < button['x'] and button['x'] + button['width'] <= name['x'] + name['width']
                        and name['y'] <= button['y'] and button['y'] + button['height'] <= name['y'] + name['height'], (name, button))

    def test_a_text_of_several_lines_has_its_buttons_in_its_frame(self):
        page = self.start({'tabs': [field_tab({**field(INPUT, Text='one\ntwo'), 'MultilineMode': True, 'ButtonClear': True})]})
        button = self.at(FIELD, '.side-button:not([hidden])')
        button.wait_for()
        frame, stands = self.at(FIELD, 'wa-textarea').bounding_box(), button.bounding_box()
        self.assertTrue(frame['x'] < stands['x'] and stands['x'] + stands['width'] <= frame['x'] + frame['width'], (frame, stands))
        button.click()
        page.wait_for_function('(kind) => window.fake.events(kind).length === 1', arg=CLEAR)

    def test_a_text_of_several_lines_is_as_tall_as_its_field(self):
        # Its author's height, and a button beside: the text took its own few lines and stood in the middle of the rest.
        self.start({'tabs': [field_tab({**field(INPUT, Text='one'), 'MultilineMode': True, 'ButtonClear': True, 'MinimumSize': '340,260'})]})
        typed = self.at(FIELD, 'wa-textarea textarea')
        typed.wait_for()
        whole, frame, inside = (one.bounding_box() for one in (self.at(FIELD), self.at(FIELD, 'wa-textarea'), typed))
        self.assertGreaterEqual(whole['height'], 260)
        self.assertAlmostEqual(frame['height'], whole['height'], delta=1)
        self.assertAlmostEqual(inside['height'], whole['height'], delta=3)
        button = self.at(FIELD, '.side-button:not([hidden])').bounding_box()
        self.assertAlmostEqual(button['height'], whole['height'], delta=3, msg='as the desktop stands it, from top to bottom')
        self.assertEqual(typed.evaluate('(text) => getComputedStyle(text).resize'), 'none')

    def test_a_picture_and_its_name_are_as_wide_as_its_author_made_it(self):
        self.start({'tabs': [field_tab({**field(PICTURE), 'MinimumSize': '320,260', 'MaximumSize': '320,260'})]})
        place, name = self.at(FIELD, '.place'), self.at(FIELD, 'wa-input')
        name.wait_for()
        self.assertEqual([round(one.bounding_box()['width']) for one in (place, name)], [320, 320])
        foot = name.bounding_box()
        self.assertAlmostEqual(foot['y'] + foot['height'] - place.bounding_box()['y'], 260, delta=1)

    def test_an_input_keeps_its_mask(self):
        page = self.start({'tabs': [field_tab(field(INPUT, Text='', Mask='999'))]})
        typed = self.at(FIELD, 'wa-input input')
        typed.focus()
        page.keyboard.type('12a3')
        self.assertEqual(typed.input_value(), '123', 'a letter where a digit stands is not taken')

    def test_view_change_while_typing_sends_nothing(self):
        page = self.start({'tabs': [field_tab(field(INPUT, Text='Acme'))]})
        typed = self.at(FIELD, 'wa-input input')
        typed.focus()
        page.keyboard.press('End')
        page.keyboard.type(' Ltd')
        self.assertEqual(typed.input_value(), 'Acme Ltd')
        self.switch_view(LABEL, Text='Acme')
        self.at(FIELD, '.text').wait_for()
        page.wait_for_timeout(200)
        self.assertEqual(self.sent(CHANGE), [], 'what was typed went with the input, uncommitted')

    def test_its_buttons_are_the_engine_s_pictures_as_large_as_the_line(self):
        # In the desktop's order - the ids every client draws them by (core/picturePredefined.h, Picture in pictures.js).
        buttons = {'Select': '617745967297002885', 'Clear': '630791783177183604', 'Open': '633805067821305535'}
        control = {**field(INPUT, Text='Acme'), 'ButtonSelect': True, 'ButtonOpen': True, 'ButtonClear': True}
        self.start({'tabs': [field_tab(control)], 'pictures': [{'id': one, 'png': png()} for one in buttons.values()]})
        shown = self.at(FIELD, '.side-button:not([hidden])')
        shown.first.wait_for()
        self.assertEqual(shown.evaluate_all('(all) => all.map((one) => one.title)'), list(buttons))
        self.assertEqual(shown.evaluate_all('(all) => all.map((one) => one.textContent)'), ['', '', ''],
                         'a picture, not a character of a font')
        # …the last at the field's very edge, as the desktop's
        room = self.at(FIELD, 'wa-input').evaluate("""(field) => field.getBoundingClientRect().right
            - field.querySelector('[title=Open]').getBoundingClientRect().right""")
        self.assertLessEqual(room, 2)
        size = """(field) => { const image = field.querySelector('.side-button img');
            return [image.getBoundingClientRect().height, parseFloat(getComputedStyle(image).fontSize)]; }"""
        drawn, line = self.at(FIELD, 'wa-input').evaluate(size)
        self.assertAlmostEqual(drawn, line, delta=0.5)
        # …and it grows with the font, as the desktop's grows with the field
        self.at(FIELD, 'wa-input').evaluate("(field) => { field.style.fontSize = '24px'; }")
        drawn, line = self.at(FIELD, 'wa-input').evaluate(size)
        self.assertAlmostEqual(drawn, 24, delta=0.5)

    def test_a_field_not_to_be_written_offers_only_to_open(self):
        # Select and Clear change the value: out of reach, as the desktop's; Open only looks (#914).
        buttons = {'ButtonSelect': True, 'ButtonOpen': True, 'ButtonClear': True}
        self.start({'tabs': [field_tab({**field(INPUT, 81, Text='Acme', ReadOnly=True), **buttons},
                                       {**field(INPUT, 82, Text='Acme'), **buttons, 'TexteditMode': False})]})
        disabled = '(all) => all.map((one) => one.disabled)'
        shown = '.side-button:not([hidden])'
        self.at(81, shown).first.wait_for()
        self.assertEqual(self.at(81, shown).evaluate_all(disabled), [True, True, False])
        self.assertEqual(self.at(82, shown).evaluate_all(disabled), [False, False, False],
                         'its text not typed, its value still picked')

    def test_a_label_no_wider_than_its_author_let_it_is_cut(self):
        text = 'Retail, USD, no VAT'
        self.start({'tabs': [field_tab({**field(LABEL, 81, Text=text), 'MaximumSize': '56,-1'},
                                       {**field(LABEL, 82, Text=text)},
                                       {**field(LABEL, 83, Text=text), 'MaximumSize': '56,-1', 'MinimumSize': '-1,60'})]})
        self.at(83, '.text').wait_for()
        height = '(text) => text.getBoundingClientRect().height'
        line = self.at(82, '.text').evaluate(height)
        self.assertAlmostEqual(self.at(81, '.text').evaluate(height), line, delta=1, msg='one line of it')
        self.assertLessEqual(self.at(81, '.text').evaluate('(text) => text.getBoundingClientRect().width'), 57)
        self.assertEqual(self.at(81, '.text').get_attribute('title'), text, 'the whole of it under the mouse')
        self.assertGreater(self.at(83, '.text').evaluate(height), line * 1.5, 'given a height, it wraps')

    def test_a_width_given_is_the_field_s_its_caption_added_on(self):
        # Two fields side by side with long captions in a form too narrow for them: squeezed, each keeps the width its
        # author gave it - the caption stands beside and does not take it (ibControl::GetMinSize).
        long = 'A caption as long as the one of a document header field'
        # The row across the form, as the server places it (its State's Stretch: the width, wx's 4).
        row = {'NodeType': 'Layout', 'Grouping': 1, 'ControlId': 90, 'State': {'Stretch': 4},
               'NodeChildren': [{**field(INPUT, 91, Caption=long, Text='NF-0000002'), 'MinimumSize': '150,-1'},
                                {**field(INPUT, 92, Caption=long, Text='Manager'), 'MinimumSize': '150,-1'}]}
        page = self.start({'tabs': [field_tab(row)]})
        page.set_viewport_size({'width': 700, 'height': 600})
        self.at(92, 'wa-input').wait_for()
        page.wait_for_timeout(200)
        for control in (91, 92):
            width = self.at(control, 'wa-input').evaluate('(input) => input.getBoundingClientRect().width')
            self.assertGreaterEqual(width, 149, (control, width))


if __name__ == '__main__':
    unittest.main()
