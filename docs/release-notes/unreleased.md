# Unreleased

Since [v2.0.0-preview.2](v2.0.0-preview.2.md).

## Breaking changes

## Application

## Script language

## Forms

## The browser client

## Metadata

## Fixes

- **A walk through two references of several types finds a field any of them has.** `Batch.Basis.Opened`, both references
  to any document, was refused with "none of the types 'Basis' may hold has it" when the first document that has a `Basis`
  allows no document with `Opened` there, though another does.
