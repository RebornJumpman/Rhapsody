# stb in Rhapsody

The two headers and the MIT license come from [stb commit 6b5799b](https://github.com/nothings/stb/tree/6b5799bae8a1fe3792691ef4b72ae26434c3e799). Rhapsody selects the MIT licensing option and embeds the notice in Help > Third-party notices.

| File | SHA-256 |
| --- | --- |
| stb_image.h | DFC2AADDA6295F67F677587773F25E5BF8C8AD427ED0DB7C518525C91E72E020 |
| stb_image_write.h | 5D89EDC8BFFD848F3E138B2A1DBEC67AADBED591894BDE16ADE7C83DC233AF9B |
| LICENSE | EB36E45C704DD0B59730115523E089B051852625B4DB0A6FE76C991900AF20E7 |

The build enables the PNG, JPEG, GIF, and BMP decoders with scalar code and memory IO. Clipboard assets use the PNG writer's callback interface over a Win32 file handle. All file paths are opened by Rhapsody through Unicode Win32 APIs.
