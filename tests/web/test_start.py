"""The start: the splash with its stages, the login when there is one, then the window with the logo beside the name."""
import unittest

from harness import PageTest, catalogue, tab


class Splash(PageTest):
    def test_is_on_the_screen_while_a_slow_stylesheet_is_on_its_way(self):
        self.serve_late('webawesome.css', 2)
        page = self.start({'tabs': [tab()]}, wait=False)
        page.wait_for_function("performance.getEntriesByName('first-contentful-paint').length > 0", timeout=1500)
        self.assertEqual(page.evaluate("[...document.styleSheets].some((sheet) => sheet.href?.endsWith('webawesome.css'))"), False,
                         'the slow stylesheet had come: this tells nothing')
        self.assertTrue(page.locator('#splash img').is_visible())
        self.assertEqual(page.locator('#splash .arrows i').count(), 3)

    def test_says_the_stages_of_the_start(self):
        page = self.start({'tabs': [tab()], 'connectLatency': 300, 'loginLatency': 300, 'fetchLatency': 300}, wait=False)
        for stage in ('Logging in', 'Opening the window'):
            page.wait_for_function('(stage) => document.querySelector("#splash .stage").textContent === stage', arg=stage,
                                   timeout=5000)

    def test_goes_once_the_form_has_its_rows(self):
        page = self.start({'tabs': [tab()], 'fetchLatency': 300}, wait=False)
        page.wait_for_selector('.client-window', state='attached', timeout=15000)
        page.wait_for_function("document.getElementById('splash').hidden", timeout=5000)
        self.assertGreater(page.locator('.tabulator-row').count(), 0, 'the splash went before the rows came')

    def test_the_answers_are_asked_for_deflated(self):
        page = self.start({'tabs': [tab()]})
        self.assertEqual(page.evaluate("""async () => (await import(new URL('./src/protocol/connection.js', document.baseURI).href))
            .Connection.beside(new URL('https://server/base/?a=1')).address"""), 'wss://server/base/client?compress=deflate')

    def test_has_the_desktop_picture(self):
        page = self.start({}, wait=False)
        page.wait_for_function("document.querySelector('#splash img').naturalWidth > 0")
        self.assertEqual(page.evaluate("document.querySelector('#splash img').naturalWidth"), 434)

    def test_an_application_with_a_logo_and_an_icon_starts_under_them(self):
        """Known once the base is reached, before anybody is let in: the login stands under the application's own."""
        drawing = '<svg xmlns="http://www.w3.org/2000/svg" width="{0}" height="{0}"><rect width="{0}" height="{0}"/></svg>'
        page = self.start({'users': ['Admin'], 'password': 'secret', 'logo': drawing.format(120), 'icon': drawing.format(32)}, wait=False)
        page.wait_for_selector('form.login', timeout=15000)
        self.assertEqual(page.evaluate("""async () => {
            const image = document.querySelector('#splash img');
            await image.decode();
            return image.naturalWidth;
        }"""), 120)
        self.assertTrue(page.evaluate("document.querySelector('link[rel=icon]').href").startswith('blob:'))


class Login(PageTest):
    def test_a_base_with_no_users_asks_nothing(self):
        page = self.start({'tabs': [tab()]})
        self.assertEqual(page.locator('form.login').count(), 0)

    def test_a_base_with_users_asks_and_the_splash_comes_back(self):
        page = self.start({'users': ['Admin'], 'password': 'secret', 'tabs': [tab()], 'loginLatency': 200}, wait=False)
        page.wait_for_selector('form.login', timeout=15000)
        page.wait_for_function("document.getElementById('splash').hidden", timeout=5000)
        page.locator('form.login wa-input input').first.fill('secret')
        page.click('form.login wa-button[type=submit]')
        page.wait_for_function("document.querySelector('#splash .stage').textContent === 'Opening the window' "
                               "&& !document.getElementById('splash').hidden", timeout=5000)
        page.wait_for_selector('.client-window', timeout=5000)
        page.wait_for_function("document.getElementById('splash').hidden", timeout=5000)

    def test_a_wrong_password_is_said_in_the_form(self):
        page = self.start({'users': ['Admin'], 'password': 'secret'}, wait=False)
        page.wait_for_selector('form.login', timeout=15000)
        page.locator('form.login wa-input input').first.fill('nope')
        page.click('form.login wa-button[type=submit]')
        page.wait_for_function("document.querySelector('form.login .refusal').textContent.includes('wrong')", timeout=5000)
        self.assertEqual(page.locator('.client-window').count(), 0)

    def test_a_start_refused_is_said_in_the_page_and_asks_nothing(self):
        # Not a name refused: the base itself. A login window over it read as a wrong password (the demo, 2026-12-04).
        # A person's login refused for anything but the name or the password is Failed (500), said as one road: not let in.
        page = self.start({'loginRefusal': {'code': 500, 'message': 'COLLATION UNICODE is not installed'}}, wait=False)
        page.wait_for_function("document.getElementById('client')?.textContent.includes('COLLATION UNICODE')",
                               timeout=15000)
        self.assertIn('Could not log in', page.locator('#client').text_content())
        page.wait_for_function("document.getElementById('splash').hidden", timeout=5000)
        self.assertEqual(page.locator('form.login').count(), 0)

    def test_a_start_refused_after_the_name_is_said_in_the_page(self):
        page = self.start({'users': ['Admin'], 'password': 'secret',
                           'loginRefusal': {'code': 500, 'message': 'COLLATION UNICODE is not installed'}}, wait=False)
        page.wait_for_selector('form.login', timeout=15000)
        page.locator('form.login wa-input input').first.fill('secret')
        page.click('form.login wa-button[type=submit]')
        page.wait_for_function("document.getElementById('client')?.textContent.includes('COLLATION UNICODE')",
                               timeout=5000)
        self.assertEqual(page.locator('form.login').count(), 0)

    def test_speaks_the_language_of_the_base_not_the_browser(self):
        words = catalogue({'Logging in': 'Вхід', 'Log in': 'Увійти'})
        page = self.start({'users': ['Admin'], 'password': 'secret', 'locale': 'uk_UA', 'loginLatency': 300}, wait=False,
                          before=lambda page: page.route('**/lang/uk/open_es.po', lambda route: route.fulfill(body=words)))
        page.wait_for_function("document.querySelector('#splash .stage').textContent === 'Вхід'", timeout=5000)
        page.wait_for_selector('form.login', timeout=15000)
        self.assertEqual(page.evaluate("document.querySelector('form.login wa-button[type=submit]').textContent"), 'Увійти')

    def test_says_no_word_of_the_browser_before_the_base_names_its_language(self):
        # A browser in a language other than its base's: the demo's English base said «Подключение к базе» in a Russian
        # browser until it answered (2026-12-08). The splash says nothing until the base names its language.
        words = catalogue({'Connecting to the base': 'Підключення до бази', 'Logging in': 'Вхід',
                           'Opening the window': 'Відкриття вікна'})

        def before(page):
            page.add_init_script("Object.defineProperty(navigator, 'language', { get: () => 'uk-UA' });"
                                 "window.stages = [];"
                                 "new MutationObserver(() => { const stage = document.querySelector('#splash .stage');"
                                 " if (stage && window.stages.at(-1) !== stage.textContent) window.stages.push(stage.textContent); })"
                                 ".observe(document, { subtree: true, childList: true, characterData: true });")
            page.route('**/lang/uk/open_es.po', lambda route: route.fulfill(body=words))

        page = self.start({'tabs': [tab()], 'locale': 'en_US', 'connectLatency': 300, 'loginLatency': 300}, before=before)
        self.assertEqual([stage for stage in page.evaluate('window.stages') if stage], ['Logging in', 'Opening the window'])

    def test_a_change_told_before_the_login_is_answered_is_asked_for_after_it(self):
        page = self.start({'tabs': [tab()], 'title': 'Trade', 'changedAtLogin': 'Trade, started', 'loginLatency': 200})
        page.wait_for_function("document.querySelector('header h1').textContent === 'Trade, started'", timeout=5000)
        frames = page.evaluate("window.fake.calls.filter((call) => call.method === 'frame').map((call) => call.params.Client ?? null)")
        self.assertNotIn(None, frames, 'the frame was asked for before the login said who the client is')
        self.assertEqual(page.locator('.ended').count(), 0)


class Header(PageTest):
    def test_the_logo_stands_beside_the_name_of_the_application(self):
        page = self.start({'tabs': [tab()], 'title': 'Trade'})
        page.wait_for_function("document.querySelector('header .logo').naturalWidth > 0")
        self.assertEqual(page.locator('header h1').inner_text(), 'Trade')
        logo = page.locator('header .logo').bounding_box()
        name = page.locator('header h1').bounding_box()
        self.assertLessEqual(logo['x'] + logo['width'], name['x'])
        self.assertLess(name['x'] - (logo['x'] + logo['width']), 16)


if __name__ == '__main__':
    unittest.main()
