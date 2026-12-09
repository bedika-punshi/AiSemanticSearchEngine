-- search_history.searched_at was created as TIMESTAMP (no time zone), so values
-- were stored in the server's local time. Convert to TIMESTAMPTZ, interpreting
-- existing values in the session time zone they were written with.
ALTER TABLE search_history
    ALTER COLUMN searched_at TYPE TIMESTAMPTZ USING searched_at AT TIME ZONE current_setting('TimeZone'),
    ALTER COLUMN searched_at SET DEFAULT now();
