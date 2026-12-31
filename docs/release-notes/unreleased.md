# Unreleased

Since [v2.0.0-preview.2](v2.0.0-preview.2.md).

## Breaking changes

## Application

- **Checking a password costs half.** The two blocks the key makes are hashed once, not at each of the 600 000 rounds.
  A request to an HTTP service signs in each time, so it is answered sooner by as much. Stored passwords are read as before.

## Script language

## Forms

## The browser client

## Metadata

## Fixes
