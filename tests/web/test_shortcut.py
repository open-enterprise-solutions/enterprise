"""A command's key pressed anywhere in the form runs the command where it stands - an entry of the form's bar, a button -
before the control with the focus has the key: an author's key goes over a standard one a table knows."""
import unittest

from harness import PageTest, table

# The events (ibProtocol::ibEvent::ibKind): a bar's command by its Id, a button pressed, a field's text, a table's
# context-menu command.
COMMAND, PRESS, INPUT, CHANGE, ACTION = 2, 3, 4, 5, 16
# The axes a control takes the room along, as the server decides them (its State's Stretch, wx's numbers): the width
# there is.
WIDTH = 4


def form(bar=None, controls=None, **extra):
    """A tab whose form has its own bar, its controls above a table."""
    one = {'title': 'Document', 'fields': [{'id': 50, 'caption': 'Number', 'text': '1'}], 'table': table(**extra)}
    if bar is not None:
        one['bar'] = bar
    if controls is not None:
        one['controls'] = controls
    return {'tabs': [one]}


def button(button_id, caption, shortcut, enabled=True, visible=True):
    return {'NodeType': 'Button', 'ControlId': button_id,
            'State': {'Caption': caption, 'Visible': visible, 'Enabled': enabled, 'Shortcut': shortcut, 'Stretch': WIDTH}}


class Shortcut(PageTest):
    def open(self, scenario):
        page = self.start(scenario)
        self.row('Item 1').click()
        return page

    def test_a_form_bar_s_key_runs_its_command(self):
        page = self.open(form(bar=[{'Id': 21, 'Caption': 'Refresh', 'Shortcut': 'F5'}]))
        page.keyboard.press('F5')
        page.wait_for_function('window.fake.events(2).length === 1')
        self.assertEqual(self.sent(COMMAND)[0]['Args'], {'Id': 21})

    def test_its_hint_names_the_key(self):
        page = self.open(form(bar=[{'Id': 21, 'Caption': 'Refresh', 'Shortcut': 'F5'}]))
        self.assertIn('(F5)', page.locator('oes-clientform > .command-bar').inner_html())

    def test_a_key_as_a_menu_writes_it_is_the_browser_s(self):
        page = self.open(form(bar=[{'Id': 21, 'Caption': 'Remove', 'Shortcut': 'Shift+Del'}]))
        page.keyboard.press('Delete')
        page.wait_for_timeout(100)
        self.assertEqual(self.sent(COMMAND), [])
        page.keyboard.press('Shift+Delete')
        page.wait_for_function('window.fake.events(2).length === 1')
        self.assertEqual(self.sent(COMMAND)[0]['Args'], {'Id': 21})

    def test_a_letter_is_matched_by_the_key_it_stands_on(self):
        page = self.open(form(bar=[{'Id': 21, 'Caption': 'Fill', 'Shortcut': 'Ctrl+Shift+F'}]))
        page.keyboard.press('Control+Shift+KeyF')
        page.wait_for_function('window.fake.events(2).length === 1')
        self.assertEqual(self.sent(COMMAND)[0]['Args'], {'Id': 21})

    def test_a_key_is_read_in_any_case_as_the_desktop_reads_it(self):
        page = self.open(form(bar=[{'Id': 21, 'Caption': 'Fill', 'Shortcut': 'ctrl+shift+f'},
                                   {'Id': 22, 'Caption': 'Remove', 'Shortcut': 'shift+del'}]))
        page.keyboard.press('Control+Shift+KeyF')
        page.wait_for_function('window.fake.events(2).length === 1')
        page.keyboard.press('Shift+Delete')
        page.wait_for_function('window.fake.events(2).length === 2')
        self.assertEqual([event['Args'] for event in self.sent(COMMAND)], [{'Id': 21}, {'Id': 22}])

    def test_a_sign_is_matched_by_the_key_it_stands_on(self):
        page = self.open(form(bar=[{'Id': 21, 'Caption': 'Zoom in', 'Shortcut': 'Ctrl+Shift+='}]))
        page.keyboard.press('Control+Shift+Equal')
        page.wait_for_function('window.fake.events(2).length === 1')
        self.assertEqual(self.sent(COMMAND)[0]['Args'], {'Id': 21})

    def test_the_plus_is_a_key_too(self):
        page = self.open(form(bar=[{'Id': 21, 'Caption': 'Add', 'Shortcut': 'Alt++'}]))
        page.keyboard.press('Alt+NumpadAdd')
        page.wait_for_function('window.fake.events(2).length === 1')
        self.assertEqual(self.sent(COMMAND)[0]['Args'], {'Id': 21})

    def test_a_group_s_member_has_its_key_too(self):
        group = {'Kind': 2, 'Caption': 'More', 'NodeChildren': [{'Id': 22, 'Caption': 'Copy', 'Shortcut': 'F9'}]}
        page = self.open(form(bar=[group]))
        page.keyboard.press('F9')
        page.wait_for_function('window.fake.events(2).length === 1')
        self.assertEqual(self.sent(COMMAND)[0]['Args'], {'Id': 22})

    def test_the_author_s_key_goes_over_the_table_s(self):
        page = self.open(form(bar=[{'Id': 21, 'Caption': 'New', 'Shortcut': 'Insert'}],
                              contextMenu=[{'Id': 11, 'Caption': 'Add', 'Shortcut': 'Insert'}]))
        page.keyboard.press('Insert')
        page.wait_for_function('window.fake.events(2).length === 1')
        self.assertEqual(self.sent(COMMAND)[0]['Args'], {'Id': 21})
        self.assertEqual(self.sent(ACTION), [])

    def test_a_disabled_entry_leaves_the_key_to_the_table(self):
        page = self.open(form(bar=[{'Id': 21, 'Caption': 'New', 'Shortcut': 'Insert', 'Enabled': False}],
                              contextMenu=[{'Id': 11, 'Caption': 'Add', 'Shortcut': 'Insert'}]))
        page.keyboard.press('Insert')
        page.wait_for_function('window.fake.events(16).length === 1')
        self.assertEqual(self.sent(ACTION)[0]['Args'], {'Id': 11})
        self.assertEqual(self.sent(COMMAND), [])

    def test_text_typed_reaches_the_server_before_the_command(self):
        page = self.start(form(bar=[{'Id': 21, 'Caption': 'Refresh', 'Shortcut': 'F5'}]))
        self.row('Item 1').wait_for()
        page.locator('oes-field wa-input input').fill('42')
        page.keyboard.press('F5')
        page.wait_for_function('window.fake.events(2).length === 1')
        kinds = [one['Event'] for one in self.sent()]
        self.assertTrue({INPUT, CHANGE} & set(kinds[:kinds.index(COMMAND)]), kinds)
        self.assertTrue(page.evaluate("document.activeElement.closest('oes-field') !== null"),
                        'the focus stays where the person is')

    def test_a_button_s_key_presses_it(self):
        page = self.open(form(controls=[button(710, 'Post', 'Ctrl+Enter')]))
        page.keyboard.press('Control+Enter')
        page.wait_for_function('window.fake.events(3).length === 1')
        self.assertEqual(self.sent(PRESS)[0]['Control'], 710)

    def test_enter_in_a_field_presses_the_main_button_after_what_was_typed(self):
        apply = button(710, 'Apply', '')
        apply['State']['Default'] = True
        page = self.start(form(controls=[button(700, 'Other', ''), apply]))
        page.locator('oes-field wa-input input').fill('42')
        page.keyboard.press('Enter')
        page.wait_for_function('window.fake.events(3).length === 1')
        kinds = [one['Event'] for one in self.sent()]
        self.assertEqual(self.sent(PRESS)[0]['Control'], 710)
        self.assertTrue({INPUT, CHANGE} & set(kinds[:kinds.index(PRESS)]), kinds)

    def test_enter_presses_no_main_button_that_is_disabled(self):
        apply = button(710, 'Apply', '', enabled=False)
        apply['State']['Default'] = True
        page = self.start(form(controls=[apply]))
        page.locator('oes-field wa-input input').fill('42')
        page.keyboard.press('Enter')
        page.wait_for_timeout(100)
        self.assertEqual(self.sent(PRESS), [])

    def test_a_disabled_button_is_not_pressed(self):
        page = self.open(form(controls=[button(710, 'Post', 'Ctrl+Enter', enabled=False)]))
        page.keyboard.press('Control+Enter')
        page.wait_for_timeout(100)
        self.assertEqual(self.sent(PRESS), [])

    def test_a_hidden_button_is_not_pressed(self):
        page = self.open(form(controls=[button(710, 'Post', 'Ctrl+Enter', visible=False)]))
        page.keyboard.press('Control+Enter')
        page.wait_for_timeout(100)
        self.assertEqual(self.sent(PRESS), [])

    def test_a_key_no_command_has_goes_on(self):
        page = self.open(form(bar=[{'Id': 21, 'Caption': 'Refresh', 'Shortcut': 'F5'}]))
        page.keyboard.press('ArrowDown')
        page.wait_for_function("document.querySelector('.current-row')?.textContent.includes('Item 2')")
        self.assertEqual(self.sent(COMMAND), [])


if __name__ == '__main__':
    unittest.main()
