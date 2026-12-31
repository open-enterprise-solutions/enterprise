# Unreleased

Since [v2.0.0-preview.2](v2.0.0-preview.2.md).

## Breaking changes

## Application

## Script language

## Forms

## The browser client

## Metadata

## Fixes

- **A form's `BeforeWrite` may ask the person.** The write of an object, a document or a constant raises the `BeforeWrite` of
  the form that shows it first: after the right to write is checked, before the transaction opens and before the object's own
  `BeforeWrite`. So the form can ask a question, warn or open a dialog there, and its `Cancel` stops the write with nothing
  opened; a document's form leaves the write and posting modes the object's handler then meets. Until now the form was asked
  inside the transaction, where a question is refused, and the write was cancelled. A write inside a transaction a script
  opened is still in it, and a question there is refused as before (#1005).
- **A walk through two references of several types finds a field any of them has.** `Batch.Basis.Opened`, both references
  to any document, was refused with "none of the types 'Basis' may hold has it" when the first document that has a `Basis`
  allows no document with `Opened` there, though another does.
- **A reference reached through a reference of several types comes back whichever kind it is.** `Batch.Basis` was read by the
  type of the first document's `Basis`: when that one is narrower than another's, the other's values came back empty in the
  table a query is unloaded to, rows and totals alike, and a report lost its headings without a word.
- **A platform built on a Mac finds a text in a set of texts again.** With the C++ library of the current macOS SDK a set looked its texts
  up in another order than it kept them in and missed some: a query that reads ten fields or more through a join was refused with
  "Column unknown".
