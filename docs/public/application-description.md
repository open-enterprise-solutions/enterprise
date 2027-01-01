# What an application says of itself

**What.** An application is a description: a root, and under it documents, catalogs, registers, each with its fields. Part of it
is meant for people - whose it is, what it is for, under which picture it stands. All of it may be read by a module, through
`Metadata`, with no name known beforehand.

**Why.** Whoever sells an application puts their own name on it, and not in the code. And code that serves any object - an
exchange, a check that everything required is filled in, a form put together by a module - needs to ask what the object
consists of, or it is written anew for each.

## Whose it is

The root's properties, under *Information*, each text in every language the application declares:

| Property | Where it is seen |
|---|---|
| Brief information, Detailed information, Copyright | the window *About*, on the desktop and in the browser, under the application's caption |
| Vendor information address, Application information address | the same window: a link where the address begins with `http://` or `https://`, a text otherwise |
| Logo | while the application starts, in place of the platform's picture; an SVG or a PNG, shown as large as it was drawn and no larger than half the screen - some 430 by 240 points is the platform's own |
| Icon | the window's title and the taskbar, the browser's tab; square, best an SVG - it is drawn sharp at every size |

What is empty is not shown, and the platform's pictures stay. They are read off the application the base holds, so a change is
seen after *Update database*. A module reads the words by the same names, in the session's language: `Metadata.Copyright`,
`Metadata.BriefInformation`.

## What an object consists of

```
Function Description(value) Public {
	object = Metadata.FindByType(TypeOf(value));
	if (object == Undefined) {
		return "";                                   // a number, a text: a value of no object
	}
	names = New Array;
	foreach (field In object.Attributes) {
		names.Add(field.Name + " (" + String(field.Type) + ")");
	}
	foreach (part In object.TabularSections) {
		names.Add(part.FullName + ", " + String(part.Attributes.Count()) + " columns");
	}
	return object.FullName + ": " + StrConcat(names, "; ");
}
```

| Of | Read |
|---|---|
| every object | `Name`, `Synonym`, `Comment` and the properties of its kind; `FullName` - `Document.Sale`, the name a query's `FROM` takes |
| a document, a catalog, a chart, a report, a data tool | `Attributes`, `PredefinedAttributes` (Ref, Date, Number, …), `TabularSections` |
| a tabular section | `Attributes`, `PredefinedAttributes` (LineNumber); its `FullName` is `Document.Sale.Goods` |
| a register | `Dimensions`, `Resources`, `Attributes`, `PredefinedAttributes` |
| an enumeration | `Values` |
| a field of any of them | `Type`, a `TypeDescription` |

- **Four ways to an object**: by its kind and name, `Metadata.Documents.Sale`; by the type of a value, `Metadata.FindByType(TypeOf(value))`;
  by its full name, `Metadata.FindByFullName("Document.Sale.Goods")`; from a value that has one, `value.GetMetadata()`.
- **A list is asked, not tried.** `Attributes.Find("Contract")` answers `Undefined` for a name that is not there; `Get` and `[ ]`
  refuse it. Case does not matter, and `foreach` hands out the objects.
- **It is the description, not the data.** The rows of a document are reached through `Documents` and by a query; the values of an
  enumeration, to be written into a field, by `foreach (rate In Enumerations.VatRates)`.
- **Written down, it is its file.** `JSONString(Metadata.Documents.Sale)` is the object as a repository keeps it
  ([application-files.md](application-files.md)).

## Where it stops

- The logo and the icon are not among the names `Metadata` answers: they are pictures for a start and a window.
- The description is read by whoever runs the code; whether they may read the data is asked where the data is read
  ([access-rights.md](access-rights.md)).
