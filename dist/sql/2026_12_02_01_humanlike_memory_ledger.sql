-- HumanLike AI memory ledger.
-- Apply this migration before enabling CoaBots.HumanLike.Memory.Enable.
-- Event rows are retained for a configurable short window; summary rows retain compact long-term aggregates.

CREATE TABLE IF NOT EXISTS `mod_coa_bot_memory_event` (
    `id` BIGINT UNSIGNED NOT NULL AUTO_INCREMENT,
    `bot_guid` BIGINT UNSIGNED NOT NULL,
    `other_guid` BIGINT UNSIGNED NOT NULL DEFAULT 0,
    `occurred_at_ms` BIGINT UNSIGNED NOT NULL,
    `subject_id` INT UNSIGNED NOT NULL DEFAULT 0,
    `event_value` INT UNSIGNED NOT NULL DEFAULT 1,
    `occurrences` INT UNSIGNED NOT NULL DEFAULT 1,
    `event_type` TINYINT UNSIGNED NOT NULL,
    `importance` TINYINT UNSIGNED NOT NULL DEFAULT 1,
    PRIMARY KEY (`id`),
    KEY `idx_bot_recent` (`bot_guid`, `id`),
    KEY `idx_event_retention` (`occurred_at_ms`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS `mod_coa_bot_memory_summary` (
    `bot_guid` BIGINT UNSIGNED NOT NULL,
    `event_type` TINYINT UNSIGNED NOT NULL,
    `other_guid` BIGINT UNSIGNED NOT NULL DEFAULT 0,
    `subject_id` INT UNSIGNED NOT NULL DEFAULT 0,
    `event_count` BIGINT UNSIGNED NOT NULL DEFAULT 0,
    `first_occurred_at_ms` BIGINT UNSIGNED NOT NULL,
    `last_occurred_at_ms` BIGINT UNSIGNED NOT NULL,
    `last_value` INT UNSIGNED NOT NULL DEFAULT 0,
    PRIMARY KEY (`bot_guid`, `event_type`, `other_guid`, `subject_id`),
    KEY `idx_summary_retention` (`last_occurred_at_ms`),
    KEY `idx_summary_other` (`other_guid`, `event_type`)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;
