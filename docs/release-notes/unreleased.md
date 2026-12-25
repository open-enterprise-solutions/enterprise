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
