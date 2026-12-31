# Unreleased

Since [v2.0.0-preview.2](v2.0.0-preview.2.md).

## Breaking changes

## Application

## Script language

## Forms

## The browser client

## Metadata

## Fixes

- **A command may close its own form and then go on.** A button's command that closed its form and then asked the
  person something, or showed a message, could take the process down: the question has the client draw a frame, the
  closed tab went with it, and its form and button were freed while the press was still running. The form is now let
  go once its event has been handled.
- **A walk through two references of several types finds a field any of them has.** `Batch.Basis.Opened`, both references
  to any document, was refused with "none of the types 'Basis' may hold has it" when the first document that has a `Basis`
  allows no document with `Opened` there, though another does.
- **A reference reached through a reference of several types comes back whichever kind it is.** `Batch.Basis` was read by the
  type of the first document's `Basis`: when that one is narrower than another's, the other's values came back empty in the
  table a query is unloaded to, rows and totals alike, and a report lost its headings without a word.
- **A platform built on a Mac finds a text in a set of texts again.** With the C++ library of the current macOS SDK a set looked its texts
  up in another order than it kept them in and missed some: a query that reads ten fields or more through a join was refused with
  "Column unknown".
