# Testing an application

**What.** A **scenario** is a set of tests of the application: a module, and nothing else. The module says its tests, one after another,
and a run calls them and tells how each came out.

```
Procedure OnStart() {
	Receipt(Items.Bolt, 10);              // before each test
}

Test("A sale takes the goods off the shelf", function () {
	Sale(Items.Bolt, 3);
	ExpectEqual(OnShelf(Items.Bolt), 7);
});

Test("More than there is cannot be sold", function () {
	ExpectError(function () {
		Sale(Items.Bolt, 11);
	}, "not enough");
});

Test("The month is closed", function () {
	CloseMonth(Date(2026, 1, 31));
	ExpectTrue(IsClosed(Date(2026, 1, 31)), "January stays open");
}, "Administrator");
```

**Where it is kept.** Scenarios are attached to the base, in a list of its own beside the users. They are no part of the application:
an update does not carry them, a customer does not get them, and one is taken from base to base as a file (`.osc`). A dump of the
base has them, as it has its users.

## The first scenario

A shop's application: the documents *Receipt* and *Sale* with a section *Goods*, the register *Stock*, a predefined item *Bolt* and
a predefined warehouse *Main*. The module says how a document is posted and what is on the shelf, prepares ten bolts, and tests
three rules:

```
Function Posted(document, Quantity) {
	document.Date = Date(2026, 1, 5);
	document.Warehouse = Catalogs.Warehouses.Main;
	line = document.Goods.Add();
	line.Item = Catalogs.Items.Bolt;
	line.Quantity = Quantity;
	document.Write(DocumentWriteMode.Posting);
	return document;
}

Function OnShelf() {
	q = New Query("SELECT S.QuantityBalance AS Quantity FROM AccumulationRegister.Stock.Balance(, Item = &Item) AS S");
	q.SetParameter("Item", Catalogs.Items.Bolt);
	found = q.Execute().Select();
	if (found.Next()) {
		return found.Quantity;
	}
	return 0;
}

Procedure OnStart() {
	Posted(Documents.Receipt.CreateDocument(), 10);
}

Test("A sale takes the goods off the shelf", function () {
	Posted(Documents.Sale.CreateDocument(), 3);
	ExpectEqual(OnShelf(), 7);
});

Test("More than there is cannot be sold", function () {
	ExpectError(function () {
		Posted(Documents.Sale.CreateDocument(), 11);
	}, "not enough");
});

Test("A seller writes a sale in its form", function () {
	sale = Documents.Sale.CreateDocument();
	form = sale.GetFormObject();
	form.Show();
	Enter(form.Controls.Customer, Catalogs.Customers.Walkin);
	Press(form, "Save");
	ExpectTrue(!sale.IsNew(), "the sale was not written");
}, "Seller, Administrator");
```

1. **Write it.** In the studio, *Administration → Testing → Create…*, the name `Stock`: its module opens as any module does. The
   text above, then *Save* - it is in the base's list; a text that does not compile is not saved, and the line is said. The
   functions a test calls stand before the tests, as in any module.
2. **Run it.** *Run…* on the same tab. A scenario runs the application the base holds, not the one being edited: where the two
   differ, the studio offers to update the base first. It starts `apptesting` beside itself. Every scenario is ticked there; leave
   this one.
3. **As three people.** On the page *Users* whoever came in is ticked: tick the storekeeper and the seller too, and press *Run*.
   The scenario is run three times, each time in a session of that user, with their roles and row restrictions, and no password is
   asked.
4. **Read it.** A line for each test of each person comes as it is run; under the list stands what the picked line says in full.
   *What did not pass* over the list leaves those lines alone, and *Output list* puts the outcomes out as a sheet, to be kept,
   printed or sent.
5. **See it fail once.** Change `7` to `8`, save, run: a test never seen red has proved nothing.

| Result | Test | Run as | What was said |
|---|---|---|---|
| Passed | A sale takes the goods off the shelf | Administrator | |
| Not passed | A sale takes the goods off the shelf | Storekeeper | the refusal, in the application's words |
| Skipped | A seller writes a sale in its form | Storekeeper | it is for Seller, Administrator |

A posting that goes through for the administrator and is refused to the storekeeper is found only so.

## Over the base's own data

A scenario is written for one base, and may lean on what stands in it: that is why it is kept beside the base and not in the
application. It finds an item by its code, takes the sales of a month, writes a document more, and carries the work through to the
report. That nothing was refused is not enough - the figures are compared:

```
Function Profit() {
	report = Reports.SalesProfit.Create().Main;
	report.SetParameter("From", Date(2026, 1, 1));
	report.SetParameter("To", Date(2026, 12, 31, 23, 59, 59));
	return report;
}

Function Revenue(report) {
	figures = New CompositionTableOutput(New ValueTable());
	report.Compose(figures);
	return figures.Total("Revenue");
}

Test("One item and all the others make the whole", function () {
	item = Catalogs.Items.FindByCode("00000250");
	ExpectTrue(!item.IsEmpty(), "this base has no such item");
	one = Profit();
	one.Settings.Filter.Add("Item", ComparisonKind.Equal, item);
	others = Profit();
	others.Settings.Filter.Add("Item", ComparisonKind.NotEqual, item);
	ExpectEqual(Revenue(one) + Revenue(others), Revenue(Profit()));
});

Test("Taken apart and built by customers it has the same total", function () {
	report = Profit();
	report.Settings.Structure.Clear();
	report.Settings.Structure.Add(CompositionNodeKind.Grouping, "Counterparty");
	ExpectEqual(Revenue(report), Revenue(Profit()));
});
```

A figure worked out by hand is the best witness. Where there is none, two roads to one figure check each other: the report and the
register read by a query; one item and all the others; the same report grouped otherwise; the total before and after a document
written in the test. The report's form opens as well, and `Press(form, "Compose")` composes it as the person's button does.

Say what a test leans on, as the second line of the first one does: on another base it tells what is missing, and not that a figure is
wrong.

What worries most - VAT, the cost price - is worth a file of its own, in a folder by its subject: opened in `apptesting` by *File →
Open* it is run alone, and the folder is run whole by `--folder`.

## The words

| Word | What it does |
|---|---|
| `Test(name, function[, roles])` | A test. `roles` - names with a comma between: whoever has none of them skips it. A function that answers `False` has failed |
| `ExpectEqual(actual, expected[, text])` | A difference is said, with the line, and the test goes on |
| `ExpectTrue(condition[, text])` | The same for a condition |
| `ExpectError(function[, word])` | The call must be refused, its words holding `word`. A write refused inside ends the test's transaction: nothing more is written in that test |
| `Press(control[, command])` | Presses a button of an open form, or a command of its bar by its name: `Press(form, "Post")`. What the person is not offered now is refused. Nobody is there to answer a question asked on the way: it is refused, and the test fails saying so. A document is posted without one, by the date it has |
| `Enter(control, value)` | A value given to a field as if typed: its `OnChange` runs. A column of a table takes it into its cell of the current row: `Press(form.Controls.Goods, "Add")`, `Enter(form.Controls.GoodsQuantity, 5)` |
| `SkipTest(reason)` | There is nothing to test here |
| `AllowRequests(host)` | Lets HTTP requests to that host out of the sandbox, in every test from there on - named as `HTTPConnection` names it: `AllowRequests("sandbox.example.com")`. What is asked of the other system stays there: name its test server |
| `Environment` | What the scenarios of one run have in common: `Environment.Insert("Held", 5)` leaves a value under a name, `Environment.Held` reads it, `Environment.WaitFor("Held", 20)` waits for it so many seconds at most |
| `OnStart`, `OnFinish` | Procedures of the module, both optional: before each test, and once after them all, whatever stopped them |

They come from the root module every scenario has, as an external data tool has its own; no other module knows them. The application's
shared modules, catalogs and documents are there as they are anywhere.

## What a run guarantees

- **Nothing stays.** Each test is a transaction that can only be rolled back: it writes, posts, reads what it wrote, and at its end the
  base is as it was - documents, movements, constants, the numbers given out. A `CommitTransaction` of the code under test keeps nothing:
  one it began is a level of the test's, one it did not begin is refused. It is the sandbox of the debugger.
- **Tests do not meet.** Each begins from what `OnStart` prepares for it, so their order does not matter.
- **A failure stops its test, not the scenario.** What `OnStart` refuses does stop it, and `OnFinish` is called all the same.
- **The rights are the person's.** A scenario is run as a user: a session with that user's roles and row restrictions, its session module
  run. The application's own start is not - neither `BeforeStart` nor `OnStart` of its module: a scenario prepares what it needs. Forms open
  and commands are pressed in code; there is no window, and a question to the person is refused aloud.
- **What a rollback cannot take back is refused** in a scenario, in words: a letter, a program started, a background job, an HTTP request -
  but to the hosts the scenario itself names (`AllowRequests`), each said in the registration journal. Code that would send one may ask `TestingMode()` and leave it out - the one word the application itself has about testing. It is for
  what reaches people and other systems, not for the rules: a posting that goes another way while it is tested has not been tested.
  Or a stand-in answers: `return ?(TestingMode(), 41.5, RateFromBank(day));` - the rest of the road is walked as in real work. Files on the disk are the scenario's own to clean up.
- **Every run is in the registration journal**: who ran it, as whom, and how each test came out. It is written past the transaction.

## Running

- **`apptesting`**, the testing application, opens a base as the workspace does. Its first tab, which is not closed, is the list: the scenarios, whom they are
  run as, and a line for each test as it comes.  *File → Open* takes a scenario from a file into a tab of its own, to run that one. The studio starts
  it by *Run* on the *Testing* tab, *Run this scenario* over a scenario's own text - saved first, and run alone, one opened from a file as
  well - or *Debug → Start debugging → Testing*, after offering to update the base: what is run is what the base holds. A
  breakpoint in a scenario, or in what it calls, stops the studio's debugger there.
- **Several at once.** *At once* on the bar says how many scenarios run beside each other, *Times each* how many times each is run as
  each person; both are kept for the next time. What runs now stands above the outcomes: the scenario, whom it is run as, the test it
  is at, for how long; and how many wait their turn. *Stop* begins no other and stops what runs.
- **Under a role alone.** The page *Roles*, *Test under roles*: each role ticked is a run of its own, by whoever sits there with that
  one role instead of their own - which of them lets a thing through is seen at once. *The roles together, as one person's* gives them
  all to one run, for a role meant to be given beside another.
- **The line picked is told whole** below the outcomes: which test, whose scenario, as whom, how long it took, what was said of it and all
  the scenario put out - to be read and copied. When a run has ended, the first test that did not pass is the line picked.
- **What each test took** stands beside it in milliseconds; the column pressed puts the slowest first. In the sheet and on the console of
  a run with no window it is said too: the same run before a change and after it shows what the change cost.
- **It is measured as it runs.** *Debug → Performance measurement*, switched on while `apptesting` is attached to the studio's
  debugger, counts the lines, the procedures and the queries of every scenario run until it is switched off: the same work, on the
  same data, before a change and after it.
- The assistant runs them by `scenario_run`, or any code in the same sandbox by its `text`; `at_once` and `times` are the bar's two
  figures, and with `wait` off it reads by `scenario_state` how the run goes; to stop in one or to measure it, by `app_run` with
  `apptesting` and the scenario's name. Connected to `apptesting` itself (*Tools → Options*), it is offered these tools and nothing that
  changes the data.
- **An update names the scenarios it leaves behind.** A scenario is written apart from the application: one that names a field renamed since
  is told of before the base is updated, in the list of what the update changes - its name, the line and what is wrong. It holds nothing
  up. `app_check` says the same.
- A run asks for the right to administer the data: it works as other people without their passwords.

## With no window

A build runs them, or a supplier before an update is handed on:

```
apptesting --file=C:\Bases\Trade --ibuser=Administrator --run --folder=C:\Trade\scenarios --at-once=4 --report=C:\Out\checked.xlsx
```

| Switch | What it says |
|---|---|
| `--run` | No window: the scenarios are run, each test is a line on the console, and the program leaves |
| `--folder` | The scenarios of this folder's `.osc` files, attached to nothing. Without it - those attached to the base. A scenario attached there that the folder has not got is named: it was not run |
| `--scenario` | One of the attached alone, by its name |
| `--person` | As whom, by the name; without it - whoever logged in |
| `--at-once` | How many beside each other |
| `--report` | The outcomes as a sheet in this file, in the format of its extension - `.xlsx`, `.pdf`, `.html`: how many tests, how many passed, and each of them |

The exit code is the answer: 0 - every test passed, 1 - one did not, 2 - nothing was run. The password is taken as any program of the
platform takes it: on the standard input, or by `--ibpwd`.

## Beside each other

People work at the same time, and so may scenarios. Each run is a session of its own with a transaction of its own, so two that change the
same item meet as two people do: the second waits until the first has ended, and a wait longer than the base allows is a refusal its test
tells. It is the way to see what a posting holds on to, and how long.

What one of them wrote another does not see: it is not kept. So "one sold the last one, the other tries" is one scenario of two steps, not
two scenarios. What they do have in common is `Environment` - a word of the scenarios alone, one for the whole run:

```
// the scenario "Holds the item"
Test("Holds the item", function () {
	Change(Items.Bolt);                     // the row is mine until this test ends
	Environment.Insert("Held", True);
	Environment.WaitFor("Tried", 20);       // the other is at the door
});

// the scenario "Wants the same item"
Test("Waits for whoever holds it", function () {
	Environment.WaitFor("Held", 20);
	Environment.Insert("Tried", True);
	Change(Items.Bolt);                     // …waits here for the row
});
```

Both ticked, two at once. Give each a part of its own, as here: two that ask "am I the first?" may both hear yes.

Values go through it as copies: a number, a text, a date, a reference, an array or a structure of them.

## Writing

*Administration → Testing* in the studio opens the list. A scenario is made there, renamed, deleted, opened: its module comes up in the
ordinary editor, with the names, the hints and the check, and *Save* puts it back into the base. *Add from file* and *Save to file* move one,
*Load from folder* and *Save all to folder* move them all. A `.osc` opened by *File → Open* is edited as a file, as a data tool is.

## Where it stops

- **Its place is a test base** - a copy of the working one, updated first. Nothing stays in a working base either, but what a test wrote
  is locked until it ends, and people wait.
- A report composed in a scenario is read in place, in the test's transaction, not beside the session.
