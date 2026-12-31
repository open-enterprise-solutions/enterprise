# Unreleased

Since [v2.0.0-preview.2](v2.0.0-preview.2.md).

## Breaking changes

## Application

## Script language

## Forms

- **A form adds columns of its own to the rows of a tabular section it shows.** An object attribute of a form declares
  columns for one of its object's tabular sections - in the studio, *Add column* on the section's row in the attribute
  tree (Name, Caption, Type in the inspector, *Delete* to remove), over MCP the attribute's `AddedColumns` in
  `form_set`. Each row of the section then holds a value of it while the form is open: a table column binds to it as
  to the section's own (`Object.Goods.Shelf`), the form's module reads and writes it per row (`Row.Shelf`), and the
  object never stores it - writing it does not modify the object, writing the object keeps nothing of it, and a
  re-read of the rows starts it empty. The form fills it from its own handlers (#785).

## The browser client

## Metadata

## Fixes

- **A walk through two references of several types finds a field any of them has.** `Batch.Basis.Opened`, both references
  to any document, was refused with "none of the types 'Basis' may hold has it" when the first document that has a `Basis`
  allows no document with `Opened` there, though another does.
- **A reference reached through a reference of several types comes back whichever kind it is.** `Batch.Basis` was read by the
  type of the first document's `Basis`: when that one is narrower than another's, the other's values came back empty in the
  table a query is unloaded to, rows and totals alike, and a report lost its headings without a word.
- **A platform built on a Mac finds a text in a set of texts again.** With the C++ library of the current macOS SDK a set looked its texts
  up in another order than it kept them in and missed some: a query that reads ten fields or more through a join was refused with
  "Column unknown".
