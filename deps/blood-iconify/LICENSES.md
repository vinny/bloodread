# Third-party icon set licenses

The `blood-iconify` source code is MIT licensed (see [LICENSE](LICENSE)).

Icon collections themselves come from upstream open source projects and keep their own licenses and attribution rules. Do not assume every icon set can be redistributed under MIT. Verify the license in the exact version of each collection you bundle.

| Prefix | Collection | Upstream license | Attribution required |
| :--- | :--- | :--- | :--- |
| `lucide` | Lucide | ISC | Keep copyright and permission notice |
| `tabler` | Tabler Icons | MIT | Keep copyright and permission notice |
| `mdi` | Material Design Icons | Apache 2.0 | Keep copyright notice and license copy |
| `fluent` | Fluent UI System Icons | MIT | Keep copyright and permission notice |
| `ph` | Phosphor | MIT | Keep copyright and permission notice |
| `fa6-solid` | Font Awesome Free (Solid) | CC BY 4.0 | Attribute Font Awesome |

When loading an `IconifyJSON` set, `blood_iconify` keeps its `info` block (including author and license SPDX identifier) attached to the parsed `IconSet` so apps and future CLI tools can report attribution accurately.
