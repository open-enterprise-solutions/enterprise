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
