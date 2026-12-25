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
