# Lokal arbetsinstruktion för första GitHub-releasen

## Innan publicering

- Godkänn långtidstestet av `9ebacbc` och kör en första installation av
  distributionsbygget på FNK0114S. Kontrollera uppstart, kalibrering,
  kartval och anslutning. Den ursprungliga appfilen innehåller en lokal
  användarsökväg från JSON-biblioteket. Den ligger kvar i den privata
  referensen. Den publika kandidaten är ombyggd från samma källor med
  `EXTRA_CXXFLAGS=-fmacro-prefix-map=…=.` och har samma flashlayout.
- Bekräfta MIT och att rättighetshavarna godkänner angiven copyright.
  Bifoga firmware- och kartlicenser med releasen. Detaljpaketet återger den
  maskinläsbara LPM2-databasen under ODbL 1.0; behåll arkivet och
  attributionen tillgängliga tillsammans med releasen.
- [Meshat anger att brokeruppgifterna för `mqtt.meshat.se` är publika](https://meshat.se/mqtt/server-info/).
  Stäm av förväntad beta-trafik, rimliga klientgränser och villkor för det
  automatiska [CoreScope-API:t](https://meshcore.meshat.se/). Begär särskilt
  besked om återdistribution av en nodcache med namn, nycklar och exakta
  positioner. Den publika kandidaten hämtar noddata själv; det privata
  provpaketet får stanna lokalt tills återdistribution kan godkännas.
- Bilder är frivilliga. Använd egna foton och skärmbilder som får delas.
  Ta bort platsmetadata och privat innehåll innan de läggs till.
- SBOM-verktygets externa NVD-uppslag kunde inte slutföras i sandlådan.
  De medföljande licenstexterna är granskade från upstream och installerat
  SDK. Vid behov, kör SDK:s licensrapport på en nätansluten maskin inför release.

## Bevara historiken och exportera granskade filer

Revisionerna och taggarna i `.git-local` innehåller lokala författaradresser
och interna arbetsanteckningar. I 29 commits granskades nåbar Git-historik
efter privata filer och nycklar. Fyndet med en lösenordsliteral hör till den
offentliga MQTT-brokern. Använd en ren första commit för GitHub och lämna
hela historiken, rå trafik, konfiguration och privata arbetsfiler lokalt.

Kör från projektroten efter godkännande. Använd en ny exportkatalog.
En verifierad lokal bundle ligger i `dist/private-preview/`. Kopiera den
till en privat plats som du kontrollerar. Kommandona nedan kan skapa en ny
backup och källexport från aktuell commit.

```sh
root=$PWD
backup="$root/dist/private-preview/meshcore-live-monitor.bundle"
pub="$root/dist/github-worktree"
(umask 077; git --git-dir=.git-local --work-tree=. bundle create "$backup" --all)
git --git-dir=.git-local --work-tree=. bundle verify "$backup"
chmod 600 "$backup"
mkdir "$pub"
git --git-dir=.git-local --work-tree=. archive HEAD -- \
    .gitignore .github ARCHITECTURE.md CHANGELOG.md CMakeLists.txt \
    LICENSE LICENSES README.md THIRD_PARTY_NOTICES.md \
    docs/INSTALL.en.md docs/INSTALL.sv.md docs/releases \
    firmware map sdcard/maps sdcard/ostergotland sdcard/wifi.example.txt src tests tools |
    tar -xf - -C "$pub"

git -C "$pub" init -b main
git -C "$pub" config user.name "DITT PUBLIKA NAMN"
git -C "$pub" config user.email "DIN_GITHUB_NOREPLY_ADRESS"
git -C "$pub" add .
git -C "$pub" status --short
git -C "$pub" commit -m "Initial public MeshCore Live Monitor source"
git -C "$pub" rev-list --all --count  # Ska ge 1
```

Backupen kan återställas med `git clone /sökväg/till/meshcore-live-monitor.bundle`.
Om egna bildfiler lagts till, granska dem och lägg till deras exakta
sökvägar i exporten.

## Skapa GitHub-repository och release

Kör först efter godkännandena ovan, från samma skal som exporten. Byt
`DITT-KONTO` mot GitHub-ägaren. Skapa ett tomt privat repository för granskning
före offentliggörande. Kontrollera att `SHA256SUMS` stämmer för exakt de
filer som ska laddas upp.

```sh
repo=DITT-KONTO/meshcore-live-monitor
tag=v1.0-beta
assets="$root/dist/v1.0-beta"
(cd "$assets" && sha256sum -c SHA256SUMS)
gh auth login
gh auth setup-git
gh repo create "$repo" --private
git -C "$pub" remote add origin "https://github.com/$repo.git"
git -C "$pub" push -u origin main
git -C "$pub" tag -a "$tag" -m "MeshCore Live Monitor v1.0-beta"
git -C "$pub" push origin "refs/tags/$tag"
base="https://github.com/$repo/blob/$tag"
sed -e "s#(../../README.md)#($base/README.md)#g" \
    -e "s#(../INSTALL\.#($base/docs/INSTALL.#g" \
    "$pub/docs/releases/$tag.md" > "$root/dist/release-notes-github.md"

gh release create "$tag" --repo "$repo" --verify-tag --draft --prerelease \
    --title "MeshCore Live Monitor $tag" \
    --notes-file "$root/dist/release-notes-github.md" \
    "$assets/meshcore-live-monitor-$tag-fnk0114s.bin" \
    "$assets/meshcore-live-monitor-$tag-sd.zip" \
    "$assets/meshcore-live-monitor-$tag-firmware-notices.zip" \
    "$assets/BUILD-INFO.txt" "$assets/SHA256SUMS"
```

Granska utkast, filer och länkar. Gå till repositoryts **Settings →
General → Danger Zone → Change repository visibility** och välj **Public**.
Publicera sedan releasen med kommandot nedan eller knappen **Publish release**.
Behåll markeringen för prerelease.

```sh
gh release edit "$tag" --repo "$repo" --draft=false
```

[GitHub CLI för releaser](https://cli.github.com/manual/gh_release_create) ·
[GitHubs instruktion för synlighet](https://docs.github.com/en/repositories/managing-your-repositorys-settings-and-features/managing-repository-settings/setting-repository-visibility)
