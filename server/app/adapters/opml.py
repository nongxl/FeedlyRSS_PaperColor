"""OPML 1.0 / 2.0 Parser and Exporter.

Preserves folder hierarchies / categories and safely extracts RSS/Atom subscription outlines.
"""

from __future__ import annotations

from typing import List, Optional
import xml.etree.ElementTree as ET
import defusedxml.ElementTree as SafeET
from pydantic import BaseModel


class OpmlFeedItem(BaseModel):
    title: str
    xml_url: str
    html_url: Optional[str] = None
    category: Optional[str] = None
    description: Optional[str] = None


class OpmlImportResult(BaseModel):
    total_found: int
    items: List[OpmlFeedItem]
    errors: List[str]


def parse_opml(content: str | bytes) -> OpmlImportResult:
    """Parse OPML XML content and extract feed items with category hierarchy."""
    if isinstance(content, str):
        content_bytes = content.encode("utf-8")
    else:
        content_bytes = content

    items: List[OpmlFeedItem] = []
    errors: List[str] = []

    try:
        root = SafeET.fromstring(content_bytes)
    except Exception as e:
        return OpmlImportResult(total_found=0, items=[], errors=[f"Invalid OPML XML: {e}"])

    body = root.find("body")
    if body is None:
        return OpmlImportResult(total_found=0, items=[], errors=["Missing <body> in OPML."])

    def walk_outlines(parent: ET.Element, current_category: Optional[str] = None):
        for outline in parent.findall("outline"):
            outline_type = outline.get("type", "").lower()
            xml_url = outline.get("xmlUrl") or outline.get("xmlurl")
            title = outline.get("title") or outline.get("text") or "Untitled Feed"
            html_url = outline.get("htmlUrl") or outline.get("htmlurl")
            description = outline.get("description")

            # If it's a feed node
            if xml_url:
                items.append(
                    OpmlFeedItem(
                        title=title.strip(),
                        xml_url=xml_url.strip(),
                        html_url=html_url.strip() if html_url else None,
                        category=current_category,
                        description=description.strip() if description else None,
                    )
                )
            else:
                # Category folder node
                folder_name = outline.get("text") or outline.get("title") or "Folder"
                new_category = f"{current_category}/{folder_name}" if current_category else folder_name
                walk_outlines(outline, new_category)

    walk_outlines(body)
    return OpmlImportResult(total_found=len(items), items=items, errors=errors)


def export_opml(feeds: list) -> str:
    """Export a list of feeds to OPML 2.0 XML string grouped by category."""
    root = ET.Element("opml", version="2.0")
    head = ET.SubElement(root, "head")
    title_elem = ET.SubElement(head, "title")
    title_elem.text = "PaperFeed Subscriptions Export"
    
    body = ET.SubElement(root, "body")

    # Group by category
    categorized: dict[Optional[str], list] = {}
    for feed in feeds:
        cat = getattr(feed, "category", None)
        categorized.setdefault(cat, []).append(feed)

    # First add uncategorized
    for feed in categorized.get(None, []):
        xml_url = getattr(feed, "url", getattr(feed, "xml_url", ""))
        site_url = getattr(feed, "site_url", getattr(feed, "html_url", None))
        attribs = {
            "type": "rss",
            "text": getattr(feed, "title", "Feed"),
            "title": getattr(feed, "title", "Feed"),
            "xmlUrl": xml_url,
        }
        if site_url:
            attribs["htmlUrl"] = site_url
        if getattr(feed, "description", None):
            attribs["description"] = feed.description
        ET.SubElement(body, "outline", **attribs)

    # Then categorized
    for cat, feed_list in categorized.items():
        if cat is None:
            continue
        cat_outline = ET.SubElement(body, "outline", text=cat, title=cat)
        for feed in feed_list:
            xml_url = getattr(feed, "url", getattr(feed, "xml_url", ""))
            site_url = getattr(feed, "site_url", getattr(feed, "html_url", None))
            attribs = {
                "type": "rss",
                "text": getattr(feed, "title", "Feed"),
                "title": getattr(feed, "title", "Feed"),
                "xmlUrl": xml_url,
            }
            if site_url:
                attribs["htmlUrl"] = site_url
            if getattr(feed, "description", None):
                attribs["description"] = feed.description
            ET.SubElement(cat_outline, "outline", **attribs)

    xml_declaration = '<?xml version="1.0" encoding="UTF-8"?>\n'
    return xml_declaration + ET.tostring(root, encoding="utf-8").decode("utf-8")
