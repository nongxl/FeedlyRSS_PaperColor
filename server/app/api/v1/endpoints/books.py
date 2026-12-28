"""Book management and sync endpoints for E-Reader mode."""

from __future__ import annotations

import os
import hashlib
from typing import List, Optional
from pathlib import Path
from fastapi import APIRouter, File, HTTPException, UploadFile, status
from fastapi.responses import FileResponse
from pydantic import BaseModel

router = APIRouter(prefix="/books", tags=["Books & E-Reader"])

BOOKS_DIR = Path("data/books")
BOOKS_DIR.mkdir(parents=True, exist_ok=True)


class BookMetadata(BaseModel):
    filename: str
    title: str
    format: str
    size: int
    sha256: str
    modified_at: float


class BookListResponse(BaseModel):
    total: int
    books: List[BookMetadata]


def _calc_sha256(filepath: Path) -> str:
    hasher = hashlib.sha256()
    with open(filepath, "rb") as f:
        while chunk := f.read(65536):
            hasher.update(chunk)
    return hasher.hexdigest()


@router.get("/list", response_model=BookListResponse)
async def list_books():
    """List all available e-books on the server."""
    books = []
    if BOOKS_DIR.exists():
        for p in BOOKS_DIR.iterdir():
            if p.is_file() and not p.name.startswith("."):
                ext = p.suffix.lower()
                if ext in [".epub", ".txt"]:
                    books.append(
                        BookMetadata(
                            filename=p.name,
                            title=p.stem,
                            format=ext[1:],
                            size=p.stat().st_size,
                            sha256=_calc_sha256(p),
                            modified_at=p.stat().st_mtime,
                        )
                    )
    # Sort recently modified first
    books.sort(key=lambda b: b.modified_at, reverse=True)
    return BookListResponse(total=len(books), books=books)


@router.post("/upload", response_model=BookMetadata)
async def upload_book(file: UploadFile = File(...)):
    """Upload a new EPUB or TXT book to the server library."""
    if not file.filename:
        raise HTTPException(status_code=400, detail="Missing filename.")

    ext = Path(file.filename).suffix.lower()
    if ext not in [".epub", ".txt"]:
        raise HTTPException(
            status_code=400,
            detail=f"Unsupported format '{ext}'. Only .epub and .txt are supported.",
        )

    dest_path = BOOKS_DIR / file.filename
    with open(dest_path, "wb") as f:
        while chunk := await file.read(65536):
            f.write(chunk)

    stat = dest_path.stat()
    return BookMetadata(
        filename=dest_path.name,
        title=dest_path.stem,
        format=ext[1:],
        size=stat.st_size,
        sha256=_calc_sha256(dest_path),
        modified_at=stat.st_mtime,
    )


@router.get("/download/{filename}")
async def download_book(filename: str):
    """Download an e-book file by filename."""
    target = BOOKS_DIR / filename
    if not target.exists() or not target.is_file():
        raise HTTPException(status_code=404, detail="Book not found.")

    media_type = "application/epub+zip" if filename.lower().endswith(".epub") else "text/plain; charset=utf-8"
    return FileResponse(
        path=str(target),
        filename=filename,
        media_type=media_type,
    )


@router.delete("/{filename}")
async def delete_book(filename: str):
    """Delete a book from the server library."""
    target = BOOKS_DIR / filename
    if not target.exists() or not target.is_file():
        raise HTTPException(status_code=404, detail="Book not found.")

    target.unlink()
    return {"status": "deleted", "filename": filename}
