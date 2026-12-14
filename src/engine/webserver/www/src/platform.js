// THE PLATFORM THIS PAGE IS OF — its version with its build, "2.0.0.3164" (GetPlatformVersion, core/build.h), named at
// connect, so a server of another build refuses the page in words (docs/public/client-protocol.md). The web server
// answers this path with its own (webServer.cpp): the page is its, whichever server its publication reaches. This file
// is what a page served by no web server reads — an editor's, a test's — and it names none.

/** The platform's version with its build; empty — named by no web server. */
export const platform = '';
