"""API v1 Router aggregation."""

from fastapi import APIRouter
from app.api.v1.endpoints import health, feeds, articles, queue, assets, device, books

api_v1_router = APIRouter(prefix="/api/v1")
api_v1_router.include_router(health.router)
api_v1_router.include_router(feeds.router)
api_v1_router.include_router(articles.router)
api_v1_router.include_router(queue.router)
api_v1_router.include_router(assets.router)
api_v1_router.include_router(device.router)
api_v1_router.include_router(books.router)
