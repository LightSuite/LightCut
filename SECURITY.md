# Security Policy

## Reporting a vulnerability

Please do not open a public issue for security problems.

Use GitHub's private vulnerability reporting: open the repository **Security** tab and click **Report a vulnerability**. This sends the report privately to the maintainers.

Include as much detail as possible:

- Affected version (`LightCut vX.Y.Z`) and Windows build.
- Steps to reproduce or a proof of concept. For problems with a video file, the smallest file that triggers it.
- Impact and any suggested fix.

LightCut treats every video as hostile input: reading one must never crash the app, use unbounded memory or CPU, or write outside the chosen output file. Anything that breaks this is a security problem.

## Supported versions

Only the latest released version receives security fixes.
