"""Dumps written by Node 22.22 (.v8), Java 21 (.java) and Go 1.26 (.gob), for objects.py, and what is in them, read against the programs that wrote them. (row, node, cell, value)"""
SAMPLES = {
    'all.gob': (
        '/4p/AwEBAVQB/4AAAREBAUEB/4IAAQFNAf+EAAEBUAH/hgABA0FueQEQAAEBTAH/iAABAUIBCgABAUMBDgABAVUBBgABAUkBBAABAUYBCAABAk9rAQIAAQRXaGVuAf+KAAEDQXJyAf+MAAEDQmlnAf'
        '+OAAEDU3ViAf+QAAECTU0B/5QAAQFFARAAAAAT/4ECAQEFW11pbnQB/4IAAQQAACL/gwQBARJtYXBbc3RyaW5nXWZsb2F0NjQB/4QAAQwBCAAAJP+FAwEBAVAB/4YAAQMBAVgBBAABAVkBBAABBE5h'
        'bWUBDAAAABz/hwIBAQ5bXWludGVyZmFjZSB7fQH/iAABEAAAEP+JBQEBBFRpbWUB/4oAAAAX/4sBAQEHWzNdaW50OAH/jAABBAEGAAAK/40FAQL/lgAAABf/jwIBAQhbXW1haW4uUAH/kAAB/4YAAC'
        'r/kwQBARltYXBbaW50XW1hcFtzdHJpbmddbWFpbi5QAf+UAAEEAf+SAAAP/5EEAQL/kgABDAH/hgAAYP+AAQMCA/0JJ8ABAQFh/vg/AQECAgLDqQABBm1haW4uUP+GAwIJAAEGA2ludAQCAAIGc3Ry'
        'aW5nDAMAAXMHZmxvYXQ2NAgEAP4EQAhbXXN0cmluZ/+XAgEC/5gAAQwAACT/mAQAAQFxDm1hcFtzdHJpbmddaW50/5kEAQL/mgABDAEEAABc/5oFAAEBawIAAQIA/wH+8D//wAH4//////////8B+P'
        '//////////Af7gPwEBAQ8BAAAADuK+ySwO5rKA//8BAwIAAQECA00BAgECAQQBAWEAAAEBBgEBegESAAA='
        , [(0, 0, 'fields', {'A': [1, -2, 300000], 'M': {'a': 1.5}, 'P': None, 'Any': None, 'L': None, 'B': {'bytes': '00ff'}, 'C': None, 'U': 18446744073709551615, 'I': -9223372036854775808, 'F': 0.5, 'Ok': True, 'When': {'datetime': '2026-12-24T08:05:00.250000'}, 'Arr': [1, 0, -1], 'Big': None, 'Sub': None, 'MM': None}), (0, 3, 'items', [None, None, None, None, None, None]), (0, 8, 'fields', {'Y': -5}), (0, 13, 'args', [{'k': 1}])]),
    'rec.gob': (
        'Kf+fAwEBAVIB/6AAAQMBAVYBBAABBE5leHQB/6AAAQRLaWRzAf+iAAAAF/+hAgEBCFtdbWFpbi5SAf+iAAH/oAAAE/+gAQIBAQQAAQEBBgIBAQgAAAA='
        , [(0, 0, 'class', 'R'), (0, 5, 'fields', {'V': 4})]),
    'many.gob': (
        'JP+FAwEBAVAB/4YAAQMBAVgBBAABAVkBBAABBE5hbWUBDAAAAAr/hgECAQQBAWEACP+GAQYCAWIABwwABHRleHQDBABUDP+bAgEC/5wAAQgAAAj/nAAC/vA/QA7/nQQBAv+eAAEMAQIAAAf/ngABAX'
        'QBAwIAAQMGAAc='
        , [(0, 0, 'fields', {'X': 1, 'Y': 2, 'Name': 'a'}), (1, 0, 'fields', {'X': 3, 'Name': 'b'}), (2, 0, 'value', 'text'), (3, 0, 'value', 42), (4, 0, 'items', [1, 2]), (5, 0, 'entries', {'t': True}), (6, 0, 'value', True), (7, 0, 'value', 7)]),
    'empty.gob': (
        'JP+FAwEBAVAB/4YAAQMBAVgBBAABAVkBBAABBE5hbWUBDAAAAAP/hgD/in8DAQEBVAH/gAABEQEBQQH/ggABAU0B/4QAAQFQAf+GAAEDQW55ARAAAQFMAf+IAAEBQgEKAAEBQwEOAAEBVQEGAAEBSQ'
        'EEAAEBRgEIAAECT2sBAgABBFdoZW4B/4oAAQNBcnIB/4wAAQNCaWcB/44AAQNTdWIB/5AAAQJNTQH/lAABAUUBEAAAABP/gQIBAQVbXWludAH/ggABBAAAIv+DBAEBEm1hcFtzdHJpbmddZmxvYXQ2'
        'NAH/hAABDAEIAAAc/4cCAQEOW11pbnRlcmZhY2Uge30B/4gAARAAABD/iQUBAQRUaW1lAf+KAAAAF/+LAQEBB1szXWludDgB/4wAAQQBBgAACv+NBQEC/5YAAAAX/48CAQEIW11tYWluLlAB/5AAAf'
        '+GAAAq/5MEAQEZbWFwW2ludF1tYXBbc3RyaW5nXW1haW4uUAH/lAABBAH/kgAAD/+RBAEC/5IAAQwB/4YAAAj/gA0DAAAAAA=='
        , [(0, 0, 'class', 'P'), (1, 0, 'fields', {'Arr': [0, 0, 0]})]),
    'local.gob': (
        'EP+JBQEBBFRpbWUB/4oAAAAT/4oADwEAAAAO4OkelQAAAAAAPA=='
        , [(0, 0, 'class', 'Time')]),
    'boxed.v8': (
        '/w9BBG4AAAAAAAAcQHhzIgJzdHoQCQAAAAAAAAAkAAQ='
        , [(0, 0, 'items', [7.0, False, 'st', 9])]),
    'dates.v8': (
        '/w9BBEQAIAxQcSp6QkQAAAAAAAD4f0QAAAAAAADwv1IiBGFiK2MDJAAE'
        , [(0, 0, 'items', [{'datetime': '2026-12-24T08:05:01.250000'}, None, {'datetime': '1969-12-31T23:59:59.999000'}, None]), (0, 2, 'args', ['ab+c', 3])]),
    'map.v8': (
        '/w87SQIiAWEiAWsnSQIiAXhvIgFzIgZzaGFyZWR7ASwDXgJeAjoG'
        , [(0, 0, 'entries', [[1, 'a'], ['k', None], [None, None]]), (0, 1, 'items', [1, 'x', None])]),
    'plain.v8': (
        '/w9vIgFhSQIiAWJJAyIBY04AAAAAAAD4PyIBZCIB6SIBZWMIFk5MdT3YAN4iAWYwIgFnXyIBaFQiA2JpZ1og0go/Tu7gc8P2D+mOAQAAACIDbmVnWhEFAAAAAAAAACIBbk4AAOD////vQSIEbmVnME'
        '4AAAAAAAAAgCIDbmFuTgAAAAAAAPh/IgNpbmZOAAAAAAAA8P8iCmtleSB3aXRoICJBA0kCSQRJBiQAA3sP'
        , [(0, 0, 'entries', {'a': 1, 'b': -2, 'c': 1.5, 'd': 'é', 'e': '世界😀', 'f': None, 'g': {'name': 'undefined'}, 'h': True, 'big': 123456789012345678901234567890, 'neg': -5, 'n': 4294967295, 'neg0': -0.0, 'nan': {'float': 'nan'}, 'inf': {'float': '-inf'}, 'key with "': [1, 2, 3]})]),
    'shared.v8': (
        '/w9BA28iAXMiBnNoYXJlZHsBXgFvIgF4SQIiBG5leHReAnsCJAAD'
        , [(0, 0, 'items', [None, None, None]), (0, 2, 'entries', {'x': 1, 'next': None})]),
    'sparse.v8': (
        '/w9BA2EzSQBJAkkESQZJZCIDZmFyIgRuYW1lIgFuQAQzYQNJAEkCSQRJBkACA0EAJAAAJAAD'
        , [(0, 1, 'entries', [[0, 1], [2, 3], [50, 'far'], ['name', 'n']]), (0, 1, 'fields', {'length': 51})]),
    'typed.v8': (
        '/w9BClwIEAAAAAAAAPg/AAAAAAAAAMBcAQMBAv9cAwT9/wQAXAsI9/////////9cCgVoZWxsb1wCAQlcBwQAAAA/XAkEAAAAAFwMCAAAAAAAAACAQgMAAAAkAAo='
        , [(0, 1, 'array', '<f8'), (0, 1, 'data', 'AAAAAAAA+D8AAAAAAAAAwA=='), (0, 3, 'array', '<i2'), (0, 4, 'array', '<i8'), (0, 7, 'array', '<u8')]),
    'view_node.v8': (
        '/w9BAkIQAAAAAAAAAAAAAAAAAAAAAFZEBAgAXgEkAAI='
        , [(0, 1, 'array', '<u4'), (0, 1, 'shape', [2])]),
    'view_v8.v8': (
        '/w9BBEIQAAAAAAAAAAAAAAAAAAAAAFZEBAgAQgQAACBAVmYABABCCPf/////////VnEACABeAVY/AQMAJAAE'
        , [(0, 0, 'items', [None, None, None, {'bytes': '000000'}]), (0, 1, 'array', '<u4'), (0, 2, 'array', '<f4'), (0, 3, 'array', '<i8')]),
    'kid.java': (
        'rO0ABXNyAAhEdW1wJEtpZKeTykO+mOl1AgATQgABYkMAAWNEAAFkRgABZkoAAWxTAAFzWgABelsAAmJzdAACW0JMAAZjb2xvdXJ0AA1MRHVtcCRDb2xvdXI7WwACY3N0AAJbQ1sAAmRzdAACW0RbAA'
        'JpaXQAA1tbSVsAAmlzdAACW0lMAAFrdAARTGphdmEvbGFuZy9DbGFzcztbAAJsc3QAAltKTAACbWV0ABJMamF2YS9sYW5nL09iamVjdDtMAAJwa3EAfgAHWwACc3N0ABNbTGphdmEvbGFuZy9TdHJp'
        'bmc7WwACenN0AAJbWnhyAAlEdW1wJEJhc2UAAAAAAAAAAQIAAkkAAmlkTAAEbmFtZXQAEkxqYXZhL2xhbmcvU3RyaW5nO3hwAAAAB3QAC2LAgO2gve24gMOp/04WP/gAAAAAAAC+gAAAAAABAAAAAA'
        'D//QF1cgACW0Ks8xf4BghU4AIAAHhwAAAAAwEC/35yAAtEdW1wJENvbG91cgAAAAAAAAAAEgAAeHIADmphdmEubGFuZy5FbnVtAAAAAAAAAAASAAB4cHQABUdSRUVOdXIAAltDsCZmsOJdhKwCAAB4'
        'cAAAAAEAYXVyAAJbRD6mjBSrY1oeAgAAeHAAAAACP+AAAAAAAAB+N+Q8iAB1nHVyAANbW0kX9+RPGY+JPAIAAHhwAAAAAnVyAAJbSU26YCZ26rKlAgAAeHAAAAABAAAAAXVxAH4AHAAAAAIAAAACAA'
        'AAA3VxAH4AHAAAAAMAAAAB/////gAAAAN2cgAQamF2YS5sYW5nLlN0cmluZ6DwpDh6O7NCAgAAeHB1cgACW0p4IAS1ErF1kwIAAHhwAAAAAQAAAAAAAAAFcQB+AA52cgADaW50AAAAAAAAAAAAAAB4'
        'cHVyABNbTGphdmEubGFuZy5TdHJpbmc7rdJW5+kde0cCAAB4cAAAAAN0AAF4cHEAfgAodXIAAltaV48gORS4XeICAAB4cAAAAAIBAA=='
        , [(0, 0, 'class', 'Dump$Kid'), (0, 1, 'fields', {'name': 'GREEN'}), (0, 5, 'data', 'AAAAAf////4AAAAD'), (0, 7, 'items', ['x', None, 'x'])]),
    'lists.java': (
        'rO0ABXNyABNqYXZhLnV0aWwuQXJyYXlMaXN0eIHSHZnHYZ0DAAFJAARzaXpleHAAAAADdwQAAAADc3IAEWphdmEubGFuZy5JbnRlZ2VyEuKgpPeBhzgCAAFJAAV2YWx1ZXhyABBqYXZhLmxhbmcuTn'
        'VtYmVyhqyVHQuU4IsCAAB4cAAAAAFzcQB+AAIAAAACc3EAfgACAAAAA3hzcgAUamF2YS51dGlsLkxpbmtlZExpc3QMKVNdSmCIIgMAAHhwdwQAAAABdAABYXhzcgARamF2YS51dGlsLkhhc2hTZXS6'
        'RIWVlri3NAMAAHhwdwwAAAAQP0AAAAAAAAF0AAFzeHNyABFqYXZhLnV0aWwuVHJlZVNldN2YUJOV7YdbAwAAeHBwdwQAAAACcQB+AARxAH4ABnhzcgAUamF2YS51dGlsLkFycmF5RGVxdWUgfNouJA'
        '2giwMAAHhwdwQAAAABc3EAfgACAAAACHhzcQB+AAAAAAAAdwQAAAAAeA=='
        , [(0, 0, 'items', [{'number': ['java.lang.Integer', 1]}, {'number': ['java.lang.Integer', 2]}, {'number': ['java.lang.Integer', 3]}]), (1, 0, 'items', ['a']), (2, 0, 'items', ['s']), (3, 0, 'items', [{'number': ['java.lang.Integer', 1]}, {'number': ['java.lang.Integer', 3]}]), (5, 0, 'fields', {'size': 0})]),
    'maps.java': (
        'rO0ABXNyABdqYXZhLnV0aWwuTGlua2VkSGFzaE1hcDTATlwQbMD7AgABWgALYWNjZXNzT3JkZXJ4cgARamF2YS51dGlsLkhhc2hNYXAFB9rBwxZg0QMAAkYACmxvYWRGYWN0b3JJAAl0aHJlc2hvbG'
        'R4cD9AAAAAAAAMdwgAAAAQAAAAA3QAA29uZXNyABFqYXZhLmxhbmcuSW50ZWdlchLioKT3gYc4AgABSQAFdmFsdWV4cgAQamF2YS5sYW5nLk51bWJlcoaslR0LlOCLAgAAeHAAAAABc3IADmphdmEu'
        'bGFuZy5Mb25nO4vkkMyPI98CAAFKAAV2YWx1ZXhxAH4ABQAAAAAAAAACc3IAEWphdmEudXRpbC5Db2xsU2VyV46rtjobqBEDAAFJAAN0YWd4cAAAAAF3BAAAAAJ0AAFhdAABYnhwcQB+AAJ4AHNxAH'
        '4AAT9AAAAAAAABdwgAAAACAAAAAXQAAWtzcgAQamF2YS5sYW5nLkRvdWJsZYCzwkopa/sEAgABRAAFdmFsdWV4cQB+AAU/+AAAAAAAAHhzcgARamF2YS51dGlsLlRyZWVNYXAMwfY+LSVq5gMAAUwA'
        'CmNvbXBhcmF0b3J0ABZMamF2YS91dGlsL0NvbXBhcmF0b3I7eHBwdwQAAAABdAABdHNyABNqYXZhLmxhbmcuQ2hhcmFjdGVyNItH2WsaJngCAAFDAAV2YWx1ZXhwAGN4c3IAE2phdmEudXRpbC5IYX'
        'NodGFibGUTuw8lIUrkuAMAAkYACmxvYWRGYWN0b3JJAAl0aHJlc2hvbGR4cD9AAAAAAAAIdwgAAAALAAAAAXQAAWhzcgARamF2YS5sYW5nLkJvb2xlYW7NIHKA1Zz67gIAAVoABXZhbHVleHABeA=='
        , [(0, 1, 'items', ['a', 'b']), (1, 0, 'entries', {'k': {'number': ['java.lang.Double', 1.5]}}), (2, 0, 'entries', {'t': {'number': ['java.lang.Character', 'c']}}), (3, 0, 'entries', {'h': {'number': ['java.lang.Boolean', True]}})]),
    'own.java': (
        'rO0ABXNyAAhEdW1wJE93bvCW94dnWsvtAwABSQABYXhwAAAABHcIAAAAYwACaGlzcgARamF2YS51dGlsLkNvbGxTZXJXjqu2OhuoEQMAAUkAA3RhZ3hwAAAAAXcEAAAAAnNyABFqYXZhLmxhbmcuSW'
        '50ZWdlchLioKT3gYc4AgABSQAFdmFsdWV4cgAQamF2YS5sYW5nLk51bWJlcoaslR0LlOCLAgAAeHAAAAABc3EAfgAEAAAAAnh6AAABLAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA'
        'AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA'
        'AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA'
        'AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAHhzcQB+AAAAAAAEdwgAAABjAAJoaXNxAH4AAgAAAAF3BAAAAAJxAH4ABnEAfgAHeHoAAAEsAAAAAAAAAAAAAAAAAAAAAAAAAA'
        'AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA'
        'AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA'
        'AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAeA=='
        , [(0, 0, 'items', [{'bytes': '0000006300026869'}, None, None]), (1, 0, 'fields', {'a': 4})]),
    'ext.java': (
        'rO0ABXNyAAhEdW1wJEV4dHAK5O05b9U8DAAAeHB3BAAAAAV0AAJpbnh0AAVhZnRlcg=='
        , [(0, 0, 'items', [{'bytes': '00000005'}, 'in']), (1, 0, 'value', 'after')]),
    'proxy.java': (
        'rO0ABXN9AAAAAQAMRHVtcCRHcmVldGVyeHIAF2phdmEubGFuZy5yZWZsZWN0LlByb3h54SfaIMwQQ8sCAAFMAAFodAAlTGphdmEvbGFuZy9yZWZsZWN0L0ludm9jYXRpb25IYW5kbGVyO3hwc3IABk'
        'R1bXAkSF9683bhDygPAgAAeHA='
        , [(0, 0, 'class', 'proxy Dump$Greeter'), (0, 1, 'class', 'Dump$H')]),
    'reset.java': (
        'rO0ABXcEAAAABXQABHNhbWVxAH4AAHl0AARzYW1lc3IACUR1bXAkQmFzZQAAAAAAAAABAgACSQACaWRMAARuYW1ldAASTGphdmEvbGFuZy9TdHJpbmc7eHAAAAAHdAALYsCA7aC97biAw6k='
        , [(0, 0, 'value', {'bytes': '00000005'}), (3, 0, 'value', 'same'), (4, 0, 'fields', {'id': 7, 'name': 'b\x00😀é'})]),
}
