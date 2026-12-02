# Rhapsody export test

This fixture includes **bold text**, *italic text*, and `inline code`. The WinAnsi sample is café, € and an em dash —.

The PNG has transparent and translucent bands. The PDF and default HTML export embed the image.

![Color sample](assets/sample.png)

> This quote should be indented in both export formats.

1. First item
2. Second item

| Feature | Result |
| :--- | ---: |
| Embedded images | Check |
| Styled text | Check |

```text
Characters such as <, >, and & should display literally.
```

## Unicode check

HTML can retain this Japanese text: 日本語. PDF should ask before substituting question marks.
