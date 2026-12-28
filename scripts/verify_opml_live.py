"""End-to-End Verification Script using real Feedly OPML export."""

import asyncio
from pathlib import Path
from sqlalchemy import select

from app.core.config import AppConfig, load_config
from app.core.database import DatabaseManager
from app.adapters.opml import parse_opml
from app.adapters.fetcher import FeedFetcher
from app.services.feed_service import FeedService
from app.services.article_extractor import ArticleExtractor
from app.services.article_service import ArticleService
from app.storage.article_storage import ArticleStorage
from app.storage.paths import StorageManager
from app.models.entities import Feed, Article


async def main():
    print("=" * 60)
    print("PaperFeed Feedly OPML 实机全链路功能验证")
    print("=" * 60)

    config = load_config()
    storage_manager = StorageManager(config)
    storage_manager.init_directories()

    db_manager = DatabaseManager(config)
    await db_manager.init_db()

    fetcher = FeedFetcher(config)
    extractor = ArticleExtractor(config)
    storage = ArticleStorage(config)
    article_service = ArticleService(extractor=extractor, storage=storage)

    # 1. 解析示例 OPML 文件
    opml_file = Path("../config/feeds.example.opml").resolve()
    print(f"\n[步骤 1] 解析 OPML 文件: {opml_file.name}")
    opml_bytes = opml_file.read_bytes()
    parsed_opml = parse_opml(opml_bytes)

    print(f"-> 发现订阅源总数: {parsed_opml.total_found}")
    print(f"-> 解析异常数: {len(parsed_opml.errors)}")

    # 2. 批量导入订阅源
    print("\n[步骤 2] 导入订阅源至 SQLite 数据库...")
    async with db_manager.session_factory() as session:
        import_stats = await FeedService.import_opml(session, parsed_opml)
    print(f"-> 导入统计: 新增入库={import_stats['imported']}, 重复跳过={import_stats['skipped']}, 错误={len(import_stats['errors'])}")

    # 3. 查看数据库当前所有订阅源
    print("\n[步骤 3] 验证数据库中的订阅源分类分布:")
    async with db_manager.session_factory() as session:
        all_feeds = await FeedService.list_feeds(session)
        print(f"-> 数据库当前共有订阅源: {len(all_feeds)} 个")
        
        # 分组统计
        cat_map = {}
        for f in all_feeds:
            cat_map[f.category or "未分类"] = cat_map.get(f.category or "未分类", 0) + 1
        for cat, cnt in sorted(cat_map.items()):
            print(f"   * 分类 [{cat}]: {cnt} 个源")

    # 4. 选择可以正常连接的源执行在线抓取测试
    candidates = [f for f in all_feeds if any(k in f.url or k in f.title for k in ("ifanr", "少数派", "机器之心", "ithome", "yystv"))]
    print(f"\n[步骤 4] 尝试在线抓取候选国内源 (共 {len(candidates)} 个)...")

    target_feed = None
    articles = []
    for cand in candidates:
        print(f"-> 正在尝试源: [{cand.title}] ({cand.url})...")
        async with db_manager.session_factory() as session:
            refresh_res = await FeedService.refresh_single_feed(session, cand.id, fetcher)
            print(f"   结果: 状态={refresh_res.get('status')}, 新增文章数={refresh_res.get('new_articles', 0)}")
            if refresh_res.get("status") in ("updated", "not_modified") and refresh_res.get("new_articles", 0) > 0:
                target_feed = cand
                stmt = select(Article).where(Article.feed_id == cand.id).order_by(Article.id.desc())
                articles = list((await session.execute(stmt)).scalars().all())
                break

    if articles:
        print(f"\n[步骤 5] 抓取到 {len(articles)} 篇文章，选择最新文章执行正文提纯:")
        sample_article = articles[0]
        print(f"-> 文章标题: {sample_article.title}")
        print(f"-> 原始链接: {sample_article.original_url}")
        print(f"-> 作者: {sample_article.author}")

        # 6. 执行 Phase 3 正文提纯、HTML 清洗与 Block 转换
        print("\n[步骤 6] 执行 Phase 3 提纯管道 (Readability / Block 标准化 / 独立持久化)...")
        async with db_manager.session_factory() as session:
            dto = await article_service.process_article(session, sample_article.id, force=True)

        print(f"-> 提取状态: {dto.content_status}")
        print(f"-> 统计字数: {dto.word_count} 字")
        print(f"-> 预估阅读时间: {dto.estimated_reading_minutes} 分钟")
        print(f"-> 结构化 Blocks 数量: {len(dto.content_blocks)}")
        print(f"-> Checksum (SHA-256): {dto.checksum}")

        # 展示前 5 个 Block 类型
        print("-> 前几个内容块预览:")
        for idx, b in enumerate(dto.content_blocks[:6]):
            preview_text = getattr(b, "text", getattr(b, "src", getattr(b, "code", "")))
            if len(preview_text) > 50:
                preview_text = preview_text[:50] + "..."
            print(f"   [{idx+1}] Block 类型: {b.type} -> {preview_text}")

        # 7. 验证磁盘独立 JSON 文件
        article_json_path = storage.get_article_file_path(sample_article.id)
        print(f"\n[步骤 7] 验证磁盘独立 JSON 文件: {article_json_path}")
        print(f"-> 文件是否存在: {article_json_path.exists()}")
        print(f"-> 文件大小: {article_json_path.stat().st_size} 字节")
    else:
        print("\n[提示] 该订阅源本次抓取未返回文章条目或需要代理，可通过配置代理继续抓取海外源。")

    await db_manager.close()
    print("\n" + "=" * 60)
    print("全链路验证完成！")
    print("=" * 60)


if __name__ == "__main__":
    asyncio.run(main())
