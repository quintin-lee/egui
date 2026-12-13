# Security Policy

## Supported Versions

The following versions currently receive security updates:

| Version | Supported |
|---------|-----------|
| master  | ✅ Supported |

## Reporting a Vulnerability

If you discover a security vulnerability, please do **not** disclose it in a public GitHub Issue. Please contact the maintainers privately:

- Email: [see GitHub profile for contact information]
- Or use GitHub's "Report a vulnerability" feature (if enabled for this repository)

Please include as much of the following information as possible in your report:

- Affected version / commit hash
- Description of the vulnerability and steps to reproduce
- Affected component (core library, porting layer, tools scripts, etc.)
- Possible mitigation steps (if any)

We will acknowledge receipt of your report within a reasonable time and work to provide a fix as soon as possible.

## Security Best Practices

- eGUI's MCU profile disables `malloc` and floating-point by default, reducing the attack surface on embedded systems.
- All inputs (touch, keys, UTF-8 text) are routed through a unified input path; boundary checks are recommended in the porting layer.
- Asset compiler tools (`css2c.py`, `font2c.py`) only process trusted local files and are not intended for untrusted remote input.

## Credits

Thanks to all security researchers who responsibly disclose issues.
