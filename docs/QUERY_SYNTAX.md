# Search syntax

Type words to find names that contain all of them. Case is ignored, and Arabic letter forms are treated alike (أ إ آ ا).

| Type | To find |
|---|---|
| `invoice 2025` | names containing both words (AND) |
| `invoice \| receipt`, `invoice OR receipt` | either word |
| `NOT temp`, `!temp` | names without the word |
| `"annual report"` | the exact phrase |
| `(jpg \| png) holiday` | groups |
| `*.pdf`, `img_????.jpg` | wildcards; they match the whole name |
| `projects/app` | a word containing `/` or `\` is looked for in the whole path |

## Filters

| Filter | Examples |
|---|---|
| Extension | `ext:pdf`, `ext:jpg;png` |
| Kind | `kind:document`, `image`, `video`, `audio`, `archive`, `code`, `executable`, `font`, `data`, `file`, `folder` |
| Size | `size:>100MB`, `size:1MB..5MB`, `size:empty` |
| Date | `modified:today`, `modified:7d`, `created:2024-05`, `date:2024-01-01..2024-06-30`, `accessed:yesterday` |
| Place | `path:invoices` (anywhere in the path), `in:"C:\Work"` (below that folder) |
| Attribute | `is:hidden`, `is:system`, `is:readonly`, `is:folder`, `is:link` |
| Name | `name:word`, `case:Word`, `startwith:img`, `endwith:_old` |
| Regular expression | `regex:^img_\d{4}` |
| Document text | `content:"rental agreement"` (needs content search switched on in Settings) |
| Meaning | `about:"contract for renting a flat"` (needs content search and the language model) |

Regular expressions run in linear time, so no pattern can hang the search. Look-around and back-references are not supported.
