# Code signing (Windows)

Unsigned `.exe` files trigger Microsoft SmartScreen ("Windows protected your PC").
The release workflow can sign `lumlauncher.exe` and `lum-cli.exe` automatically.
If no certificate is configured the build is just left unsigned.

But my launcher not popular and I have nothing to do