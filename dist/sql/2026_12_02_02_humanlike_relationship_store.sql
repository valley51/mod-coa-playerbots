-- Directed HumanLike bot -> player relationship aggregates.
-- Apply after 2026_12_02_01_humanlike_memory_ledger.sql and before enabling relationship-aware behavior.
-- Scores are bounded 0..1000. Relationship tier is derived in C++ from scores and event counts.

CREATE TABLE IF NOT EXISTS `mod_coa_bot_relationship` (
    `bot_guid` BIGINT UNSIGNED NOT NULL,
    `other_guid` BIGINT UNSIGNED NOT NULL,
    `affinity_score` SMALLINT UNSIGNED NOT NULL DEFAULT 0,
    `trust_score` SMALLINT UNSIGNED NOT NULL DEFAULT 0,
    `conflict_score` SMALLINT UNSIGNED NOT NULL DEFAULT 0,
    `interaction_count` BIGINT UNSIGNED NOT NULL DEFAULT 0,
    `positive_interaction_count` BIGINT UNSIGNED NOT NULL DEFAULT 0,
    `negative_interaction_count` BIGINT UNSIGNED NOT NULL DEFAULT 0,
    `first_interaction_at_ms` BIGINT UNSIGNED NOT NULL,
    `last_interaction_at_ms` BIGINT UNSIGNED NOT NULL,
    `last_decay_at_ms` BIGINT UNSIGNED NOT NULL,
    `last_event_type` TINYINT UNSIGNED NOT NULL,
    PRIMARY KEY (`bot_guid`, `other_guid`),
    KEY `idx_relationship_bot_rank` (`bot_guid`, `trust_score`, `affinity_score`),
    KEY `idx_relationship_last_interaction` (`last_interaction_at_ms`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;
