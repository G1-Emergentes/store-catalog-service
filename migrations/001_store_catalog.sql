CREATE SCHEMA store_catalog;

CREATE TABLE store_catalog.stores (
    id uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    owner_user_id uuid NOT NULL,
    name text NOT NULL CHECK (length(name) BETWEEN 1 AND 120),
    external_url text NOT NULL DEFAULT '',
    active boolean NOT NULL DEFAULT true,
    created_at timestamptz NOT NULL DEFAULT now()
);

CREATE TABLE store_catalog.catalog_items (
    id uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    store_id uuid NOT NULL REFERENCES store_catalog.stores(id),
    sku text NOT NULL CHECK (sku ~ '^[A-Za-z0-9_.-]{1,64}$'),
    name text NOT NULL CHECK (length(name) BETWEEN 1 AND 120),
    description text NOT NULL CHECK (length(description) BETWEEN 1 AND 1000),
    category text NOT NULL CHECK (category IN ('TOP','BOTTOM','ONE_PIECE','OUTERWEAR','FOOTWEAR','ACCESSORY')),
    color text NOT NULL CHECK (color IN ('','BLACK','WHITE','GRAY','BLUE','RED','GREEN','YELLOW','ORANGE','PURPLE','PINK','BROWN','BEIGE','MULTICOLOR')),
    size text NOT NULL DEFAULT '',
    image_url text NOT NULL DEFAULT '',
    external_url text NOT NULL DEFAULT '',
    active boolean NOT NULL DEFAULT true,
    updated_at timestamptz NOT NULL DEFAULT now(),
    UNIQUE (store_id, sku),
    UNIQUE (store_id, id)
);

CREATE TABLE store_catalog.qr_codes (
    id uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    store_id uuid NOT NULL,
    item_id uuid NOT NULL,
    kind text NOT NULL CHECK (kind IN ('EXHIBITION', 'ACQUISITION')),
    sale_unit_ref text,
    revoked_at timestamptz,
    created_at timestamptz NOT NULL DEFAULT now(),
    FOREIGN KEY (store_id, item_id) REFERENCES store_catalog.catalog_items(store_id, id),
    UNIQUE (store_id, sale_unit_ref),
    CHECK ((kind = 'ACQUISITION') = (sale_unit_ref IS NOT NULL))
);

CREATE UNIQUE INDEX exhibition_per_item ON store_catalog.qr_codes (item_id)
    WHERE kind = 'EXHIBITION' AND revoked_at IS NULL;

CREATE TABLE store_catalog.qr_claims (
    qr_id uuid PRIMARY KEY REFERENCES store_catalog.qr_codes(id),
    user_id uuid NOT NULL,
    item_snapshot jsonb NOT NULL,
    garment_id uuid UNIQUE,
    created_at timestamptz NOT NULL DEFAULT now(),
    completed_at timestamptz,
    CHECK ((garment_id IS NULL) = (completed_at IS NULL))
);

CREATE TABLE store_catalog.store_api_keys (
    id uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    store_id uuid NOT NULL REFERENCES store_catalog.stores(id),
    label text NOT NULL CHECK (length(label) BETWEEN 1 AND 120),
    token_hash text NOT NULL UNIQUE CHECK (token_hash ~ '^[0-9a-f]{64}$'),
    catalog_write boolean NOT NULL DEFAULT true,
    qr_issue boolean NOT NULL DEFAULT true,
    revoked_at timestamptz,
    created_at timestamptz NOT NULL DEFAULT now()
);

CREATE FUNCTION store_catalog.reserve_claim(p_id uuid, p_user uuid)
RETURNS TABLE (state text, snapshot jsonb, garment uuid)
LANGUAGE plpgsql SET search_path = '' AS $$
DECLARE
    v_qr store_catalog.qr_codes;
    v_claim store_catalog.qr_claims;
    v_item jsonb;
BEGIN
    SELECT * INTO v_qr FROM store_catalog.qr_codes
     WHERE id = p_id AND kind = 'ACQUISITION' FOR UPDATE;
    IF NOT FOUND THEN
        RETURN QUERY SELECT 'NOT_FOUND'::text, NULL::jsonb, NULL::uuid;
        RETURN;
    END IF;

    SELECT * INTO v_claim FROM store_catalog.qr_claims WHERE qr_id = p_id;
    IF FOUND THEN
        IF v_claim.user_id <> p_user THEN
            RETURN QUERY SELECT 'TAKEN'::text, NULL::jsonb, NULL::uuid;
        ELSE
            RETURN QUERY SELECT 'OK'::text, v_claim.item_snapshot, v_claim.garment_id;
        END IF;
        RETURN;
    END IF;

    IF v_qr.revoked_at IS NULL THEN
        SELECT to_jsonb(i) INTO v_item FROM store_catalog.catalog_items i
        JOIN store_catalog.stores s ON s.id = i.store_id
        WHERE i.id = v_qr.item_id AND i.active AND s.active;
    END IF;
    IF v_item IS NULL THEN
        RETURN QUERY SELECT 'NOT_FOUND'::text, NULL::jsonb, NULL::uuid;
        RETURN;
    END IF;

    INSERT INTO store_catalog.qr_claims(qr_id, user_id, item_snapshot)
    VALUES (p_id, p_user, v_item);
    RETURN QUERY SELECT 'OK'::text, v_item, NULL::uuid;
END
$$;

GRANT USAGE ON SCHEMA store_catalog TO store_catalog_app;

GRANT SELECT, UPDATE, INSERT ON ALL TABLES IN SCHEMA store_catalog TO store_catalog_app;

REVOKE EXECUTE ON FUNCTION store_catalog.reserve_claim(uuid, uuid) FROM PUBLIC;

GRANT EXECUTE ON FUNCTION store_catalog.reserve_claim(uuid, uuid) TO store_catalog_app;

