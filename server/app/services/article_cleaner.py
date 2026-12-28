"""HTML Sanitizer and Structured Content Block Converter."""

from __future__ import annotations

import re
from typing import List, Optional
from bs4 import BeautifulSoup, NavigableString, Tag
from app.models.article_blocks import (
    CodeBlock,
    ContentBlock,
    HeadingBlock,
    HorizontalRuleBlock,
    ImageBlock,
    ListBlock,
    ParagraphBlock,
    QuoteBlock,
)

DISALLOWED_TAGS = {
    "script",
    "style",
    "noscript",
    "iframe",
    "frame",
    "object",
    "embed",
    "form",
    "input",
    "button",
    "nav",
    "header",
    "footer",
    "aside",
    "svg",
    "select",
    "textarea",
}

NOISE_CLASS_ID_REGEX = re.compile(
    r"(advertisement|ad-container|ad-wrapper|banner|sponsor|social-share|share-buttons|newsletter|cookie-notice|related-posts|disclaimer)",
    re.IGNORECASE,
)


def clean_html_to_soup(html_content: str) -> BeautifulSoup:
    """Strip dangerous tags, scripts, and obvious noise containers from HTML."""
    soup = BeautifulSoup(html_content, "html.parser")

    # 1. Decompose all disallowed tags
    for tag in soup.find_all(list(DISALLOWED_TAGS)):
        tag.decompose()

    # 2. Decompose elements matching noise class or id
    for elem in soup.find_all(True):
        if not isinstance(elem, Tag) or getattr(elem, "attrs", None) is None:
            continue
        class_val = elem.attrs.get("class", [])
        classes = " ".join(class_val) if isinstance(class_val, list) else str(class_val)
        elem_id = str(elem.attrs.get("id", ""))
        if NOISE_CLASS_ID_REGEX.search(classes) or NOISE_CLASS_ID_REGEX.search(elem_id):
            elem.decompose()

    return soup


def html_to_blocks(html_content: str) -> List[ContentBlock]:
    """Convert cleaned HTML content into an ordered list of structured ContentBlocks."""
    soup = clean_html_to_soup(html_content)
    blocks: List[ContentBlock] = []

    # If the root has a body, start from body; otherwise soup
    container = soup.body if soup.body else soup

    def process_element(elem: Tag):
        tag_name = elem.name.lower() if elem.name else ""

        # Headings
        if tag_name in ("h1", "h2", "h3", "h4", "h5", "h6"):
            level = int(tag_name[1])
            text = elem.get_text(strip=True)
            if text:
                blocks.append(HeadingBlock(level=level, text=text))
            return

        # Preformatted Code
        if tag_name == "pre":
            code_elem = elem.find("code")
            code_text = code_elem.get_text() if code_elem else elem.get_text()
            lang = None
            if code_elem and code_elem.get("class"):
                for c in code_elem["class"]:
                    if c.startswith("language-") or c.startswith("lang-"):
                        lang = c.split("-", 1)[1]
                        break
            if code_text.strip():
                blocks.append(CodeBlock(language=lang, code=code_text.rstrip()))
            return

        # Blockquote
        if tag_name == "blockquote":
            text = elem.get_text(separator="\n", strip=True)
            if text:
                blocks.append(QuoteBlock(text=text))
            return

        # Lists
        if tag_name in ("ul", "ol"):
            ordered = (tag_name == "ol")
            items = []
            for li in elem.find_all("li", recursive=False):
                li_text = li.get_text(strip=True)
                if li_text:
                    items.append(li_text)
            if items:
                blocks.append(ListBlock(ordered=ordered, items=items))
            return

        # Horizontal Rule
        if tag_name == "hr":
            blocks.append(HorizontalRuleBlock())
            return

        def _extract_img_src(img_tag: Tag) -> Optional[str]:
            # Prefer lazy-load real image URLs (e.g., ITHome data-original, WeChat/sspai data-src)
            for attr in ("data-original", "data-actualsrc", "data-src", "data-lazy-src", "src"):
                val = img_tag.get(attr)
                if not val or not isinstance(val, str):
                    continue
                url = val.strip()
                if not url or url.startswith("data:"):
                    continue
                if url.startswith("//"):
                    url = "https:" + url
                low = url.lower()
                # Skip common lazy-load 1x1 / transparent placeholders when falling back to src
                if attr == "src" and any(p in low for p in ("/t.png", "placeholder", "blank.gif", "1x1", "loading.gif")):
                    continue
                return url
            return None

        # Figure / Image
        if tag_name == "figure":
            img = elem.find("img")
            caption_elem = elem.find("figcaption")
            caption = caption_elem.get_text(strip=True) if caption_elem else None
            img_src = _extract_img_src(img) if img else None
            if img and img_src:
                blocks.append(
                    ImageBlock(
                        src=img_src,
                        alt=(img.get("alt") or "").strip() or None,
                        caption=caption,
                    )
                )
            return

        if tag_name == "img":
            src = _extract_img_src(elem)
            if src:
                blocks.append(
                    ImageBlock(
                        src=src,
                        alt=(elem.get("alt") or "").strip() or None,
                    )
                )
            return

        # Paragraphs or general containers
        if tag_name == "p":
            # Check for inline images inside paragraph
            images = elem.find_all("img")
            for img in images:
                img_src = _extract_img_src(img)
                if img_src:
                    blocks.append(
                        ImageBlock(
                            src=img_src,
                            alt=(img.get("alt") or "").strip() or None,
                        )
                    )
                img.decompose()

            text = elem.get_text(strip=True)
            if text:
                blocks.append(ParagraphBlock(text=text))
            return

        # Recurse child tags for divs/sections
        for child in elem.children:
            if isinstance(child, Tag):
                process_element(child)

    for top_child in container.children:
        if isinstance(top_child, Tag):
            process_element(top_child)

    return blocks


def text_to_blocks(plain_text: str) -> List[ContentBlock]:
    """Fallback: convert plain text (or raw summary) to paragraph blocks."""
    blocks: List[ContentBlock] = []
    paragraphs = [p.strip() for p in plain_text.split("\n\n") if p.strip()]
    for p in paragraphs:
        blocks.append(ParagraphBlock(text=p))
    return blocks
