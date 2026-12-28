"""Reading Queue Allocation and Selection Algorithms."""

from __future__ import annotations

from collections import defaultdict
from datetime import datetime, timedelta, timezone
from typing import Dict, List, Set, Tuple
from app.core.config import AppConfig
from app.models.entities import Article, Feed, ReadingState
from app.models.queue_dto import ContentPoolEnum, ReadingStateEnum


class QueueScheduler:
    """Computes curated reading queue based on time budgets and pool balance."""

    def __init__(self, config: AppConfig):
        self.config = config

    def classify_pool(self, published_at: datetime, now: datetime) -> ContentPoolEnum:
        """Classify article into fresh, backlog, or archive based on publication age."""
        if published_at.tzinfo is None:
            published_at = published_at.replace(tzinfo=timezone.utc)
        if now.tzinfo is None:
            now = now.replace(tzinfo=timezone.utc)

        fresh_cutoff = now - timedelta(hours=self.config.reading_queue.fresh_window_hours)
        backlog_cutoff = now - timedelta(days=self.config.reading_queue.backlog_window_days)

        if published_at >= fresh_cutoff:
            return ContentPoolEnum.FRESH
        elif published_at >= backlog_cutoff:
            return ContentPoolEnum.BACKLOG
        else:
            return ContentPoolEnum.ARCHIVE

    def calculate_priority_score(
        self,
        article: Article,
        pool: ContentPoolEnum,
        is_saved: bool,
        state: str,
        now: datetime,
    ) -> int:
        """Calculate an explainable sorting score for candidate queue items."""
        score = 0

        # Saved articles get substantial priority bump
        if is_saved:
            score += 500

        # In-progress articles should stay high so users can finish them
        if state == ReadingStateEnum.IN_PROGRESS.value:
            score += 300

        # Fresh pool: newer articles get higher score
        if pool == ContentPoolEnum.FRESH:
            age_hours = max(0.1, (now - article.published_at.replace(tzinfo=timezone.utc)).total_seconds() / 3600.0)
            # Give higher boost to articles within 24h
            score += max(0, int(150 - age_hours * 2))
        elif pool == ContentPoolEnum.BACKLOG:
            # Backlog articles: prevent starvation by boosting older unread articles gradually
            age_days = (now - article.published_at.replace(tzinfo=timezone.utc)).total_seconds() / 86400.0
            score += min(100, int(age_days * 10))

        return score

    def curate_queue(
        self,
        candidates: List[Tuple[Article, Feed, Optional[ReadingState]]],
        current_queued_article_ids: Set[int],
        now: Optional[datetime] = None,
    ) -> List[Tuple[Article, ContentPoolEnum, int]]:
        """Select articles to satisfy the target reading time budget without feed domination.

        Returns:
            List of (Article, ContentPoolEnum, priority_score)
        """
        if now is None:
            now = datetime.now(timezone.utc)

        target_minutes = self.config.reading_queue.target_inventory_minutes
        max_per_feed = self.config.reading_queue.max_articles_per_feed
        fresh_ratio = self.config.reading_queue.fresh_ratio

        fresh_budget = target_minutes * fresh_ratio
        backlog_budget = target_minutes * (1.0 - fresh_ratio)

        # 1. Filter out READ and DISMISSED articles (unless saved)
        eligible: List[Tuple[Article, Feed, Optional[ReadingState], ContentPoolEnum, int]] = []
        for article, feed, reading_state in candidates:
            state_val = reading_state.state if reading_state else ReadingStateEnum.NEW.value
            is_saved = reading_state.is_starred if reading_state else False

            # Exclude finished or dismissed items unless explicitly saved
            if state_val in (ReadingStateEnum.READ.value, ReadingStateEnum.DISMISSED.value) and not is_saved:
                continue

            pool = self.classify_pool(article.published_at, now)
            score = self.calculate_priority_score(article, pool, is_saved, state_val, now)
            eligible.append((article, feed, reading_state, pool, score))

        # Sort all candidates by score descending
        eligible.sort(key=lambda x: x[4], reverse=True)

        selected: List[Tuple[Article, ContentPoolEnum, int]] = []
        feed_counts: Dict[int, int] = defaultdict(int)
        accumulated_fresh_minutes = 0
        accumulated_backlog_minutes = 0

        # Separate pools
        fresh_candidates = [item for item in eligible if item[3] == ContentPoolEnum.FRESH]
        backlog_candidates = [item for item in eligible if item[3] in (ContentPoolEnum.BACKLOG, ContentPoolEnum.ARCHIVE)]

        def can_add(art: Article, fid: int) -> bool:
            return feed_counts[fid] < max_per_feed

        # 2. Pick from Fresh candidates up to fresh_budget
        for art, feed, state_rec, pool, score in fresh_candidates:
            if not can_add(art, feed.id):
                continue
            mins = max(1, art.estimated_reading_minutes)
            selected.append((art, pool, score))
            feed_counts[feed.id] += 1
            accumulated_fresh_minutes += mins
            if accumulated_fresh_minutes >= fresh_budget:
                break

        # 3. Pick from Backlog candidates up to backlog_budget
        for art, feed, state_rec, pool, score in backlog_candidates:
            if not can_add(art, feed.id):
                continue
            mins = max(1, art.estimated_reading_minutes)
            selected.append((art, pool, score))
            feed_counts[feed.id] += 1
            accumulated_backlog_minutes += mins
            if accumulated_backlog_minutes >= backlog_budget:
                break

        # 4. If total minutes still below target, backfill from remaining candidates regardless of pool
        total_minutes = accumulated_fresh_minutes + accumulated_backlog_minutes
        if total_minutes < target_minutes:
            already_selected_ids = {item[0].id for item in selected}
            remaining = [item for item in eligible if item[0].id not in already_selected_ids]

            for art, feed, state_rec, pool, score in remaining:
                if not can_add(art, feed.id):
                    continue
                mins = max(1, art.estimated_reading_minutes)
                selected.append((art, pool, score))
                feed_counts[feed.id] += 1
                total_minutes += mins
                if total_minutes >= target_minutes:
                    break

        # Final sort by priority score descending
        selected.sort(key=lambda x: x[2], reverse=True)
        return selected

