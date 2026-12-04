# Conky docs

There are three YAML files that contain the documentation:

- [`variables.yaml`](variables.yaml): Documents each object or variable
- [`config_settings.yaml`](config_settings.yaml): Documents global configuration settings
- [`lua.yaml`](lua.yaml): Documents Conky's Lua API

The `desc` field within the docs can be formatted with Markdown; however, _do
not_ include headings within `desc` fields, as that will break the man page
output. In Markdown, headings begin with `#`.

The supported documentation fields are:

- `name`: the name of the thing
- `desc`: a markdown-formatted description of the thing
- `args`: optional list of arguments
- `default`: an optional default value, if applicable
- `added_since`: first Conky release that includes a config setting or variable.
  The website and man page display this as “Added in” with the version.
- `deprecated_since`: optional version string (e.g. `"1.24.3"`) marking the
  release in which the entry was deprecated. When set, the entry is rendered as
  deprecated and `desc` is treated as migration guidance (what to use instead)
  rather than a description of the old behaviour.
- `removed_since`: optional version string marking the release in which the
  entry was removed. Takes precedence over `deprecated_since` (a setting may be
  deprecated in one release and removed in a later one). Omit both for settings
  that are in active use.

## Version metadata

Set `added_since` in the same PR that introduces a config setting or variable.
Use a quoted version such as `added_since: "1.28.0"` for a known target release,
or `added_since: unreleased` while the target is undecided. Before tagging a
release, confirm the version for entries shipping for the first time and
replace any `unreleased` values on those entries.

Leave the field absent on older entries whose introduction version has not been
verified. Keep the original value when updating or deprecating an entry.

## Updating docs

The man page is based on [`man.md.j2`](man.md.j2), which is a Jinja2 template.
The generated markdown is used to generate a final man page using
[`pandoc`](https://pandoc.org/). Generating the final man page is a two-step
process:

1. Run `render.py` to process `man.md.j2`:
   ```console
   $ ./render.py man.md.j2 > man.md
   ```
2. Run `pandoc` to convert the markdown into a man page:
   ```console
   $ pandoc --standalone -f markdown -t man man.md > conky.1
   ```

These steps are also part of the CMake build, and can be executed by configuring
the build with `-DBUILD_DOCS=ON`. When building the docs with CMake, target
files are written to the CMake build directory, and not necessarily the same
path as the source files.
