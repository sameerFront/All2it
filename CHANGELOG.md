# Changelog

## Unreleased

- Fixed: an additional folder written with / instead of \ was skipped without a message (Windows)
- a2cli says when it cannot open a folder

## 0.1.0-beta.3

- Fixed: pressing Down after a search outlined the first result without selecting it, so Copy and the preview did nothing
- Fixed: Ctrl+comma and other shortcuts with punctuation did not work with an Arabic keyboard layout (Windows)
- Fixed: an unneeded horizontal scroll bar appeared when files changed while results were shown

## 0.1.0-beta.2

- First packages for Linux, macOS and Windows on ARM
- Optional search by meaning, in many languages, with a language model that runs on your computer (`about:`)
- Starts faster: the index is loaded while the windows are built
- The fast NTFS scan reads the file table once instead of twice
- The installer adds the Start menu entry and the uninstaller for all users
- Fixed: files could vanish from the results when a drive was unplugged while they were being changed
- Fixed: folders moved onto exFAT, FAT32 and network drives appeared without their contents
- Fixed: files in a folder that was just created or renamed could be missing from the results for a moment (drives without a journal, macOS, Linux)
- Fixed: on exFAT, FAT32 and other drives without a journal, a file moved to another folder could leave a result that does not exist
- Fixed: Open and Copy could do nothing for a few seconds after the index was reorganised
- Fixed: bulk rename doubled literal backslashes

## 0.1.0-beta.1

First public beta, for Windows x64.

- Instant name and path search with filters, boolean operators, wildcards and regular expressions
- Live index without administrator rights; optional faster first scan with them
- Optional search inside documents
- File operations, bulk rename, quick search, saved searches, disk usage and duplicate tools
- Fixed before release: the result list could lose its selection after a large clean-up of the index; the fast NTFS scan missed 0.3 % of a real drive and read the file table twice
