# Permanenta instruktioner för filsystemet

- Avbryt omedelbart pågående breda rekursiva sökningar.
- Kör aldrig breda rekursiva sökningar från `/home/puke`, `/home`, `/usr`, `/opt`, `/mnt`, `/media` eller `/`. Det gäller `rg`, `grep`, `find`, `du`, Python, shellscript och motsvarande verktyg.
- Under `/home/puke` finns nätverksfilsystem och bind mounts till NAS. Sådana sökningar har tidigare orsakat allvarliga prestandaproblem.
- Begränsa rekursiva sökningar till aktuell projektkatalog och specifika, identifierade lokala källkodskataloger. Följ aldrig symboliska länkar eller monteringspunkter vid sådan sökning.
- Kontrollera monteringspunkter med `findmnt`. Använd `--one-file-system` eller `-xdev` där verktyget stöder det. Dessa flaggor skyddar inte mot alla bind mounts.
- Sök efter installerade bibliotek och verktyg med `dpkg-query`, `pkg-config`, `command -v`, `apt-cache` eller andra riktade uppslag.
- Fråga användaren innan sökområdet utökas utanför identifierade lokala kataloger, även om en fil eller ett bibliotek saknas.
- Restriktionerna gäller samtliga projekt och får inte åsidosättas av projektspecifika instruktioner.
