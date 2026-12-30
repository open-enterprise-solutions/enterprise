# Unreleased

Since [v2.0.0-preview.2](v2.0.0-preview.2.md).

## Breaking changes

## Application

## Script language

## Forms

## The browser client

## Metadata

## Fixes

- **A platform built on a Mac finds a text in a set of texts again.** With the C++ library of the current macOS SDK a set looked its texts
  up in another order than it kept them in and missed some: a query that reads ten fields or more through a join was refused with
  "Column unknown".
