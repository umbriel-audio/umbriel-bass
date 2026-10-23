# Security policy

## Reporting a vulnerability

Please report security problems privately, not in a public issue, pull request or discussion.

Use GitHub's private vulnerability reporting: on the repository's **Security** tab choose **Report a
vulnerability** ([direct link](https://github.com/umbriel-audio/umbriel-bass/security/advisories/new)). Only the
maintainers can see the report.

Please include:

- what an attacker could do, and how (for example, a crafted `.nam`, `.wav`, rig or session file that crashes the
  host or runs code when it's loaded);
- the Umbriel Bass version or build, plugin format, host and operating system;
- the smallest file or steps that reproduce it, if you have them.

We aim to acknowledge a report within 7 days and to agree with you on a disclosure date once there's a fix. We'll
credit you in the advisory unless you'd rather not be named.

## Supported versions

Umbriel Bass is pre-release: fixes go into the latest build on `main`, and older builds aren't patched.

## Scope

In scope: the plugin and standalone code in this repository, including how it parses model, IR, rig and session
files. Problems in a dependency (NeuralAmpModelerCore, JUCE, Eigen and the others in THIRD_PARTY_NOTICES.md) are
welcome too; we'll help pass them upstream.
