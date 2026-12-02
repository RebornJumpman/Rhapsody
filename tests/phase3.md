---
title: Rhapsody Phase 3
...

# Rendering and editing

This paragraph has **bold**, *italic*, `inline code`, an escaped \* and an entity &amp;.
Try clicking a word in the heading or this paragraph. Its source should open at the click.

> A quote with a lazy
continuation and a [reference link][example].

1. An ordered item
   - A nested bullet
2. A second item

```c
int answer = 42;
```

***

## GitHub Flavored Markdown

- [x] Checked
- [ ] Unchecked

~~Struck through~~ and https://example.org.

| Feature | Status |
| :--- | ---: |
| Heading | Rendered |
| Code | Rendered |

## Pandoc subset

A note reference[^sample] and inline math $x_1 + y$. The following code stays literal: `[^sample]`.

Term *with emphasis*
: A **definition**.
    Continuation on a second source line.
: A second definition.

[^sample]: A footnote with *emphasis*.
    The note continues here.

$$
\alpha + \beta
$$

[example]: https://example.org

![Image alt text](example.png)
