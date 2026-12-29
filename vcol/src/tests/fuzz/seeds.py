"""First inputs for the fuzz targets of fuzz.c: python3 -I seeds.py OUT [folder with .vcol files of tests/safe.c ...]
Makes OUT/safe, OUT/cmd and OUT/dump. For the database target: FUZZ_DB_SEED=file ./fuzz_cmd -runs=1 OUT/cmd/<any>, then one byte ("0" or "1") behind that file."""
import glob
import hashlib
import os
import sys

SQL = [
    "SELECT * FROM t", "SELECT a, b, c*2 FROM t WHERE a > 1 AND b IS NOT NULL ORDER BY c DESC LIMIT 2",
    "SELECT count(*), sum(c), min(d) FROM t GROUP BY b HAVING count(*) > 0", "SELECT t.a, u.j FROM t LEFT JOIN u ON t.a = u.a",
    "WITH x AS (SELECT a FROM t UNION ALL SELECT a FROM u) SELECT DISTINCT a FROM x",
    "WITH RECURSIVE r(n) AS (SELECT 1 UNION ALL SELECT n+1 FROM r WHERE n < 5) SELECT * FROM r",
    "SELECT a, row_number() OVER (PARTITION BY b ORDER BY a), sum(c) OVER () FROM t", "INSERT INTO t VALUES (9,'x',1,'2024-02-29') ON CONFLICT DO NOTHING",
    "UPDATE t SET b = upper(b), c = c + 1 WHERE a IN (SELECT a FROM u) RETURNING *", "DELETE FROM u WHERE a = 1; SELECT * FROM u",
    "CREATE TABLE z (k INTEGER PRIMARY KEY, v TEXT NOT NULL CHECK (length(v) < 9) DEFAULT 'q', UNIQUE (v)); INSERT INTO z (k) VALUES (1)",
    "ALTER TABLE t ADD COLUMN e INTEGER DEFAULT 5", "CREATE INDEX i ON t (b); DROP INDEX i", "BEGIN; UPDATE t SET c = 0; SAVEPOINT s; DELETE FROM t; ROLLBACK TO s; COMMIT",
    "SELECT CASE WHEN a = 1 THEN 'x' ELSE substr(b, 2, 3) END || coalesce(b, '') FROM t", "SELECT j::json->'x'->>0, n::text, CAST(a AS REAL) FROM u",
    "SELECT date '2020-01-31' + 1, extract(year from d) FROM t", "SELECT * FROM t WHERE b LIKE 'o%' OR b ~ '^t.*e$'",
    "SELECT EXISTS (SELECT 1 FROM u WHERE u.a = t.a), (SELECT max(n) FROM u) FROM t", "CREATE VIEW w AS SELECT a FROM t; SELECT * FROM w", "SHOW TABLES",
    "SELECT p.x FROM t WHERE p.x > 1 AND f = '1/3'", "UPDATE t SET p.x = 2 WHERE p.x IS NULL",
    "PRAGMA table_info(t)", "DROP TABLE u", "MERGE INTO t USING u ON t.a=u.a WHEN MATCHED THEN DELETE",
]
CHECKS = ["a > 0 AND b IS NOT NULL", "length(b) BETWEEN 1 AND 9 OR a IN (1, 2, 3)", "CASE WHEN a > 1 THEN b = 'x' ELSE TRUE END", "b LIKE 'a%' AND NOT (a % 2 = 0)"]
DOCS = [
    '{"find":"docs","filter":{"x.y":{"$gt":1}},"$db":"d"}',
    '{"aggregate":"docs","pipeline":[{"$match":{"_id":{"$in":[1,2]}}},{"$unwind":"$x.y"},{"$group":{"_id":"$x","n":{"$sum":1}}},{"$sort":{"n":-1}}],"cursor":{},"$db":"d"}',
    '{"update":"docs","updates":[{"q":{"_id":1},"u":{"$set":{"z":1},"$push":{"x.y":{"$each":[4],"$slice":2}}},"upsert":true}],"$db":"d"}',
    '{"delete":"docs","deletes":[{"q":{"_id":2},"limit":1}],"$db":"d"}',
    '{"insert":"n","documents":[{"a":{"$date":"2020-01-01T00:00:00Z"},"b":{"$numberDecimal":"1.5"}}],"$db":"d"}',
    '{"findAndModify":"docs","query":{"_id":1},"update":[{"$set":{"q":{"$add":["$_id",1]}}}],"new":true,"$db":"d"}', '{"distinct":"docs","key":"_id","$db":"d"}',
    '{"createIndexes":"docs","indexes":[{"key":{"x":1},"name":"x_1"}],"$db":"d"}',
    '{"find":"docs","filter":{"$expr":{"$eq":[{"$type":"$x"},"string"]}},"projection":{"x":1},"sort":{"_id":-1},"limit":1,"$db":"d"}',
    '{"listCollections":1,"$db":"d"}', '{"drop":"docs","$db":"d"}',
]
KEYS = [
    "SET a 1\nINCRBY a 5\nGET a\nEXPIRE a 100\nTTL a", "HSET h f v g w\nHGETALL h\nHINCRBY h n 2\nHSCAN h 0", "LPUSH l a b c\nLRANGE l 0 -1\nLPOP l 2\nLINSERT l BEFORE a z",
    "ZADD z 1 a 2 b\nZRANGEBYSCORE z -inf +inf WITHSCORES\nZUNIONSTORE y 1 z\nZPOPMIN z", "SADD s 1 2 3\nSINTER s s\nSMEMBERS s",
    "XADD x * a 1\nXRANGE x - +\nXGROUP CREATE x g 0\nXREADGROUP GROUP g c STREAMS x >", "MULTI\nSET a 1\nEXEC\nDISCARD",
    "SETBIT b 7 1\nBITCOUNT b\nBITFIELD b GET u4 0\nBITPOS b 1", "PFADD p a b\nPFCOUNT p", "GEOADD g 13.3 38.1 P\nGEOSEARCH g FROMMEMBER P BYRADIUS 10 km ASC",
    "SETRANGE q 5 hello\nGETRANGE q 0 -1\nAPPEND q x", "KEYS *\nSCAN 0\nDBSIZE\nTYPE a\nOBJECT ENCODING a",
]
BSON = ["160000000268656c6c6f0006000000776f726c640000", "0c0000001061000100000000"]
DUMPS = [
    b"--\n-- PostgreSQL database dump\n--\nSET client_encoding = 'UTF8';\nCREATE TABLE public.t (\n    a integer NOT NULL,\n    b text DEFAULT 'x'::text,\n    c numeric(8,2)\n);\n"
    b"COPY public.t (a, b, c) FROM stdin;\n1\tone\\\\n\t1.50\n2\t\\N\t\\N\n\\.\nALTER TABLE ONLY public.t ADD CONSTRAINT t_pkey PRIMARY KEY (a);\nCREATE INDEX i ON public.t USING btree (b);\n",
    b"-- MySQL dump 10.13  Distrib 8.0\n/*!40101 SET NAMES utf8mb4 */;\nDROP TABLE IF EXISTS `t`;\nCREATE TABLE `t` (\n  `a` int NOT NULL AUTO_INCREMENT,\n  `b` varchar(20) DEFAULT NULL,\n"
    b"  `e` enum('x','y') DEFAULT 'x',\n  PRIMARY KEY (`a`),\n  KEY `k` (`b`)\n) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;\nINSERT INTO `t` VALUES (1,'o\\'ne','x'),(2,NULL,'y');\n",
    b"PRAGMA foreign_keys=OFF;\nBEGIN TRANSACTION;\nCREATE TABLE t(a INTEGER PRIMARY KEY, b TEXT, c BLOB);\nINSERT INTO t VALUES(1,'one',X'00ff');\nINSERT INTO t VALUES(2,NULL,3.5);\n"
    b"CREATE UNIQUE INDEX i ON t(b);\nCOMMIT;\n",
    b'{"_id":{"$oid":"507f1f77bcf86cd799439011"},"a":1,"b":[1,{"c":null}],"d":{"$date":"2020-01-01T00:00:00Z"}}\n{"_id":2,"a":"x"}\n',
    b"*3\r\n$3\r\nSET\r\n$1\r\na\r\n$1\r\n1\r\n*4\r\n$4\r\nHSET\r\n$1\r\nh\r\n$1\r\nf\r\n$1\r\nv\r\n*4\r\n$4\r\nZADD\r\n$1\r\nz\r\n$1\r\n1\r\n$1\r\nm\r\n",
]


def main(out, *folders):
    def put(kind, data):
        with open(os.path.join(out, kind, hashlib.sha256(data).hexdigest()[:32]), "wb") as f:
            f.write(data)
    for kind in ("safe", "cmd", "dump"):
        os.makedirs(os.path.join(out, kind), exist_ok=True)
    for text in SQL:
        put("cmd", b"0" + text.encode())
    for first, texts in ((b"3", DOCS), (b"4", KEYS), (b"6", CHECKS)):
        for text in texts:
            put("cmd", first + text.encode())
    for text in BSON:
        put("cmd", b"5" + bytes.fromhex(text))
    for kind, dump in enumerate(DUMPS, 1):
        put("dump", bytes([kind]) + dump)
        put("dump", b"\0" + dump)
    for path in (p for d in folders for p in glob.glob(os.path.join(d, "*.vcol"))):
        name = os.path.basename(path)
        if os.path.getsize(path) < 20000 and name.startswith(("good", "bad")):
            with open(path, "rb") as f:
                data = f.read()
            put("safe", data + b"\0")
            put("safe", data + b"\1")


main(*sys.argv[1:])
