# Contributing

Thank you for considering a contribution to **eGUI**! Please take a few minutes to review the following guidelines before submitting issues or pull requests.

---

## Code of Conduct

This project follows the [Contributor Covenant Code of Conduct](CODE_OF_CONDUCT.md). Please read and abide by it.

---

## How to Contribute

### 1. Report Issues (Bug Report / Feature Request)

Use GitHub Issues and choose the appropriate template:

- [Bug Report](.github/ISSUE_TEMPLATE/bug_report.md)
- [Feature Request](.github/ISSUE_TEMPLATE/feature_request.md)

When reporting a Bug, please provide:

- eGUI version / Git commit hash
- Target platform (MCU: STM32 / ESP32 / RISC-V etc., or PC Desktop)
- Build options (`EGUI_DESKTOP=0|1`, `EGUI_USE_FREETYPE`, etc.)
- Minimal reproducible code or steps
- Expected behavior vs. actual behavior

### 2. Submit Code (Pull Request)

1. **Fork** this repository and create your feature branch:
   ```bash
   git checkout -b feature/your-feature-name
   ```
2. Make sure your code follows the project style (C11, `clang-format`, see `.clang-format` if present).
3. Add or update relevant tests:
   - MCU core: `tests/mcu/test_egui.c`
   - PC Desktop: `tests/desktop/test_desktop.c`
   - Tools scripts: `tests/tools/test_tools.py`
4. Build and run all tests locally:
   ```bash
   cmake -B build -DEGUI_ENABLE_SANITIZERS=ON
   cmake --build build -j
   ctest --test-dir build --output-on-failure
   ```
5. Commit and push:
   ```bash
   git commit -m "feat: ..."
   git push origin feature/your-feature-name
   ```
6. Open a Pull Request on GitHub using the [PR template](.github/PULL_REQUEST_TEMPLATE.md).

### Commit Message Convention

Follow [Conventional Commits](https://www.conventionalcommits.org/):

```
<type>(<scope>): <subject>

<body>
```

Examples:
- `feat(core): add egui_resize for desktop windows`
- `fix(stm32): correct DMA flush_cb signature`
- `docs(readme): update CSS subset table`
- `test(tools): add css2c specificity regression`

Types include: `feat`, `fix`, `docs`, `style`, `refactor`, `test`, `chore`, `perf`, `ci`, `build`, `revert`.

---

## Project Structure Overview

```
include/egui/  Public headers (egui.h, async.h, ft.h; forwarding headers in include/)
src/           Core implementation (core/, font/, async/, overlay/, widgets/)
port/          Platform porting layer (mcu/, sim/, desktop/)
cmake/         CMake modules (egui_sources.cmake, egui_deps.cmake)
tools/         Asset compilers (css2c, font2c, img2c)
examples/      Example projects (mcu_demo/, pc_workbench/)
tests/         Unit tests (mcu/, desktop/, tools/)
```

---

## Review and Merge

- All PRs require at least one maintainer approval.
- CI must be fully green (compilation, unit tests, headless smoke tests).
- PRs involving public API changes must update `include/egui/egui.h` and `README.md`.

---

## License

This project is licensed under the [MIT License](LICENSE). By submitting code, you agree to release your contributions under the same license.
