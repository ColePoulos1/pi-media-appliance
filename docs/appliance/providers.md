# Catalog and playback providers

Catalog lookup, release discovery and playback are separate steps. If a title appears but Play fails, record the first failing step and the redacted error. A result in Prowlarr history proves only that the search reached Prowlarr.

| Step | What the appliance uses | Where to look |
| --- | --- | --- |
| Browse and search | TMDb title IDs, metadata and artwork. The private [image build](build-image.md) supplies the project credential. For desktop development Kodi reads `TMDB_API_KEY` from its environment. | [TMDb authentication](https://developer.themoviedb.org/docs/authentication-application) |
| Find releases | Query The RarBg by ID and [BitSearch](https://bitsearch.eu/api) by name in parallel with optional Prowlarr. Merge by normalized hash. | [Developer guide](https://therarbg.com/developers/) · [Prowlarr API](https://prowlarr.com/docs/api/) |
| Verify and play | The Pi checks hashes with TorBox using the viewer's own account. Confirm the exact member and its size before resolving a temporary link. Automatic additions require a cache hit. Only the viewer can request an uncached download. | [TorBox API](https://api.torbox.app/docs) · [Selection contract](stream-selection.md) |

For episodes, The RarBg checks the series ID with both the episode and season. If discovery returns no usable hashes, no cached copy or no confirmed member, one automatic pass tries the show name with labels such as `S01E02`, `S01` and `Season 1`. Both passes share the playback deadline, cancellation and checked hashes. A different episode order or an absolute number alone cannot establish a match.

Some daily shows use air dates in place of episode numbers. The fallback also searches by date when exactly one episode in the catalog season has that date. A date-labelled file must match the show and date, with any supplied episode title checked against the catalog. For talk shows with a host named after “Starring”, the host name can stand in for the show name only with a matching guest or episode title. Prowlarr uses this dated fallback for talk shows and the season code for other shows. Ambiguous packs still fail verification. Reopening an episode from its season updates older index entries with available date information.

Home places Popular before Trending. The [mixed Trending feed](https://developer.themoviedb.org/reference/trending-all) has no theatrical release filter. Checking [regional release types](https://developer.themoviedb.org/reference/movie-release-dates) would require individual movie requests. Upcoming titles can still appear.

Keep credentials outside Git. Treat the project credential in both artifacts as extractable. Before distribution, check [TMDb terms](https://www.themoviedb.org/api-terms-of-use), cache retention, the [approved logo](https://www.themoviedb.org/about/logos-attribution) and required notice in Credits. Confirm permission for the intended use of each hosted service.

## Retrieval and caching

The retrieval dialog reports the current operation. A countdown shows the time left in the current lookup or startup attempt. When TorBox supplies download progress, that fraction drives the bar instead. Back and Cancel stop local playback and polling. They never delete an accepted TorBox download.

After exhausting immediate sources, offer a download only for a matching release missing from a successful cache check. Require the title and year when supplied, or an exact episode or verified date. A season name alone is insufficient. Apply playback exclusions, omit known zero-seeder releases, and prefer existing downloads, then releases with at least ten reported seeders, then fewer, then unknown. Ten is a provisional threshold. The usual quality preferences break ties within each group. Display aggregate release size separately from verified file size.

**Cache on TorBox for later** returns to browsing after acceptance. **Cache on TorBox and play when ready** waits up to 15 minutes, polling the account entry every three seconds. Check for an existing hash before submitting and reconcile a lost response without repeating the POST. Store the last accepted hash privately under the profile’s `appliance/downloads/`, scoped to account and title. Play checks it again even if the indexers drop the release. Never play until the account reports completion and presence, the requested member is unambiguous, and the file passes normal ranking and eligibility checks. See [TorBox Create Torrent](https://api-docs.torbox.app/operations/create_torrent).

## Coverage check

Use the default combined build for acceptance. The existing `--bitsearch-evaluation` option isolates BitSearch from The RarBg for comparisons. A successful search or cache hit alone does not establish a playable file.

1. Compare against Fen Light+ with CoCoScrapers and Prowlarr. Record versions and enabled sources. Use the same TorBox account close in time for both runs. Leave Prowlarr unconfigured on the appliance and take the owner's server offline for that run.
2. Expand the private starting sample of two movies and three episodes, including anime and a conflicting season pack. Include uncached and ambiguous controls. Neither control should start playback or acquire anything automatically. Test explicit caching separately with an authorized download.
3. Count releases found, correct members confirmed, cache hits and successful starts by adapter. For movies and episodes separately, divide titles playable on both systems by titles playable on the reference setup. The proposed target is about 90% for each group. Report sample sizes and sanitized failures. Keep titles, captures and account data private.
