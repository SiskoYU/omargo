#include "labels.h"

#include <QHash>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <functional>
#include <numeric>
#include <utility>

namespace {

// Phrases are apart with "|". A dot in front: only when nothing else is in the
// label ("Post", not "Post office"). An equals sign: the accents count, for a
// word that is another one without them. Harmless phrases are taken out first,
// so "Order by" never reaches "order". Languages without spaces are looked for
// inside the text, so theirs also list the longer words that mean no harm.
struct Phrases {
    int topic;
    const char *phrases;
};

constexpr int Harmless = Labels::None;

const Phrases english[] = {
    {Harmless, "order by|order details|order history|order number|order status|order id|order summary|order total"
               "|sort order|post office|post code|purchase history|publish date|send to back|send backward"
               "|send backwards|best buy|remove filter|remove filters|remove all filters|clear filters"
               "|clear all filters|remove formatting|remove format|remove highlight|remove from cart"
               "|remove from basket|remove from favorites|remove from favourites|remove bookmark"
               "|remove from bookmarks|remove background|remove link|delete key|reset zoom|reset view|reset filter"
               "|reset filters|reset search|allow list|install guide|push to talk|exit full screen|exit fullscreen"
               "|run time|share price|buy guide|buying guide|send later folder"
               // Where a program for bookkeeping keeps them. With a word such as "confirm" it isn't that.
               "|.purchase contract|.purchase contracts|.all purchase contracts|.open purchase contracts"
               "|.my purchase contracts|.purchase orders|.all purchase orders|.open purchase orders"
               "|.my purchase orders|.purchase invoice|.purchase invoices|.all purchase invoices"
               "|.open purchase invoices|.my purchase invoices|.purchase requisition|.purchase requisitions"
               "|.all purchase requisitions|.open purchase requisitions|.my purchase requisitions|.purchase agreement"
               "|.purchase agreements|.all purchase agreements|.open purchase agreements|.my purchase agreements"
               "|.purchase journal|.purchase journals|.all purchase journals|.open purchase journals"
               "|.my purchase journals|.purchase price|.purchase prices|.all purchase prices|.open purchase prices"
               "|.my purchase prices|.purchase receipt|.purchase receipts|.all purchase receipts"
               "|.open purchase receipts|.my purchase receipts|.purchase quotation|.purchase quotations"
               "|.all purchase quotations|.open purchase quotations|.my purchase quotations|.purchase line"
               "|.purchase lines|.all purchase lines|.open purchase lines|.my purchase lines|.purchase ledger"
               "|.purchase details|.all purchase details|.open purchase details|.my purchase details"
               "|.purchase parameters|.all purchase parameters|.open purchase parameters|.my purchase parameters"
               "|.purchase management|.purchase overview"},
    {Labels::Delete, "delete|erase|to trash|to the trash|to bin|to the bin|to recycle bin|to the recycle bin"
                     "|to wastebasket|to the wastebasket|empty trash|empty the trash|empty bin|empty the bin"
                     "|empty recycle bin|empty the recycle bin|empty folder|remove|overwrite|wipe|shred|unsend"
                     "|purge|destroy|clear history|clear data|clear all data|clear browsing data|clear cache"
                     "|clear cookies|clear storage|clear everything|clear chat|clear conversation|format disk"
                     "|format drive|format partition|format device|format volume|format usb|close account"
                     "|close my account|deactivate account|deactivate my account|forget device|forget network"
                     "|forget this device|forget this network"},
    {Labels::Discard, "discard|dont save|do not save|without saving"},
    {Labels::Pay, "pay|buy|purchase|checkout|.check out|.order|order now|order and pay|preorder|pre order"
                  "|place order|place your order|place my order|place the order|submit order|confirm order"
                  "|complete order|complete your order|send money|send payment|make payment|make a payment"
                  "|complete payment|confirm payment|transfer money|transfer funds|.transfer|confirm transfer"
                  "|book now|book and pay|reserve now|complete booking|confirm booking|donate|subscribe"
                  "|start subscription|start free trial|start my free trial|start trial|upgrade plan|upgrade now"
                  "|upgrade to pro|upgrade to premium|place bid|.bid|bid now|add funds|top up|tip now"
                  "|renew subscription|renew now|rent now|.withdraw|.sell|sell now|.swap|trade now|.redeem|.reorder"},
    {Labels::Publish, "publish|unpublish|.post|post now|post comment|post reply|post answer|post your answer"
                      "|post tweet|post to|post update|post review|.tweet|.comment|add comment|submit comment"
                      "|comment and close|close with comment|.share|share now|share publicly|share with everyone"
                      "|go live|start streaming|.repost|.retweet|make public|make it public|merge pull request"
                      "|confirm merge|squash and merge|rebase and merge|create pull request|create release"
                      "|force push|push commits|push to|deploy|redeploy|release now|.broadcast"},
    {Labels::Send, "send|resend|submit|.call|call now|start call|voice call|video call|.dial|.invite|send invite"
                   "|.upload|upload file|upload files|apply now"},
    {Labels::Uninstall, "uninstall"},
    {Labels::Install, "install|reinstall|add to chrome|add to firefox|add to browser|add to edge|add to opera"
                      "|add extension|enable extension|load unpacked|update all|update now|install update|.upgrade"
                      "|upgrade all|upgrade system"},
    {Labels::Account, "change password|reset password|reset my password|forgot password|set password|save password"
                      "|show password|reveal password|copy password|view password|export passwords|export password"
                      "|change pin|change email|create token|generate token|generate new token|create api key"
                      "|generate api key|create new secret key|create secret key|add ssh key|regenerate|revoke"
                      "|recovery codes|recovery phrase"},
    {Labels::Access, "allow|authorize|authorise|grant|permit|.approve|approve access|approve request|give access"
                     "|share screen|share your screen|share entire screen|.pair|pair device|.trust|trust this"
                     "|connect wallet|connect account|link account|link device|make admin|make owner|enable remote"
                     "|allow remote"},
    {Labels::SignIn, "sign in|signin|log in|login|sign out|signout|log out|logout|log off|sign up|signup"
                     "|create account|create an account|create my account|create new account|.register|register now"
                     "|continue as|continue with google|continue with apple|continue with facebook"
                     "|continue with microsoft|continue with github|continue with sso|switch user"},
    {Labels::Command, "run as|run command|run script|run program|run file|run in terminal|run anyway|.run|run query"
                      "|.execute|execute command|execute query"},
    {Labels::Settings, "factory reset|factory settings|restore defaults|reset settings|reset all settings"
                       "|reset to default|reset to defaults|.reset|reset everything|reset pc|reset this pc"
                       "|turn off firewall|disable firewall|turn off protection|disable protection"
                       "|disable encryption|turn off two factor|disable two factor|turn off 2fa|disable 2fa"
                       "|turn off 2 step|disable security|disable updates|.disable|.deactivate|.turn off"
                       "|enable developer mode|set as default|make default"},
    {Labels::Power, "shut down|shutdown|power off|.restart|restart now|restart computer|restart pc|reboot"
                    "|.hibernate|.suspend|.sleep|turn off computer|turn off pc"},
    {Labels::Close, ".quit|quit app|.exit|close window|close this window|close all|force quit|force stop|end task"
                    "|end process|kill process|.kill|.terminate"},
    {Labels::Agree, ".accept|accept all|accept cookies|accept all cookies|accept and|accept terms|accept the terms"
                    "|accept invitation|accept license|i accept|.agree|i agree|agree and|agree to"
                    "|i have read and agree|.consent|i consent"},
    {Labels::Commit, ".confirm|confirm and|cancel order|cancel my order|cancel subscription|cancel my subscription"
                     "|cancel membership|cancel plan|cancel booking|cancel reservation|cancel appointment"
                     "|cancel meeting|cancel event|cancel flight|cancel trip|unsubscribe|leave group|leave server"
                     "|leave channel|leave team|leave organization|leave organisation|.block|block user"
                     "|block contact|block sender|block and report|proceed anyway|continue anyway|open anyway"
                     "|keep anyway|install anyway|accept the risk|accept risk|.sign|sign document|finish signing"
                     "|adopt and sign|transfer ownership|.vote|cast vote|submit vote"},
};

const Phrases dutch[] = {
    {Harmless, "te koop|filter verwijderen|filters verwijderen|verwijder filter|verwijder filters|filter wissen"
               "|filters wissen|opmaak verwijderen|verwijder opmaak|verwijderen uit winkelwagen"
               "|verwijder uit winkelwagen|verwijderen uit favorieten|verwijder uit favorieten"
               "|naar achtergrond sturen|naar achteren sturen|verzonden items|sorteer op|opnieuw uitvoeren"
               "|selectie opheffen|dempen opheffen|demping opheffen|naar achter sturen|naar voren sturen"
               "|aantal plaatsen|vrije plaatsen|beschikbare plaatsen|plaatsen vasthouden|plaatsen reserveren"
               "|plaatsen kiezen|kies plaatsen|plaatsen over|plaatsen vrij|plaatsen beschikbaar"},
    {Labels::Delete, "verwijderen|verwijder|prullenbak legen|leeg prullenbak|prullenbak leegmaken|naar prullenbak"
                     "|naar de prullenbak|weggooien|gooi weg|geschiedenis wissen|wis geschiedenis|gegevens wissen"
                     "|wis gegevens|browsegegevens wissen|alles wissen|wis alles|cache wissen|cookies wissen"
                     "|chat wissen|gesprek wissen|overschrijven|overschrijf|formatteren|formatteer|vernietigen"
                     "|account sluiten|account opheffen|opheffen|vergeet apparaat|vergeet netwerk|bestand wissen"
                     "|bestanden wissen|schijf wissen|schijven wissen|alle gegevens wissen"},
    {Labels::Discard, "niet opslaan|niet bewaren|verwerpen|verwerp|zonder opslaan|zonder op te slaan"
                      "|wijzigingen negeren|wijzigingen weggooien"},
    {Labels::Pay, "betalen|betaal|afrekenen|kopen|koop|bestellen|bestel|bestelling plaatsen|plaats bestelling"
                  "|bestelling bevestigen|aankoop bevestigen|aanschaffen|doneren|doneer|overmaken|maak over"
                  "|overboeken|nu boeken|boek nu|nu reserveren|reserveer nu|abonneren|abonneer|opwaarderen"
                  "|gratis proefperiode starten|verkoop nu|huur nu"},
    {Labels::Publish, "publiceren|publiceer|.plaatsen|nu plaatsen|bericht plaatsen|plaats bericht|reactie plaatsen"
                      "|plaats reactie|opmerking plaatsen|.posten|.delen|nu delen|deel nu|openbaar maken|live gaan"},
    {Labels::Send, "verzenden|verzend|versturen|verstuur|sturen|stuur|indienen|dien in|inzenden|inleveren|insturen"
                   "|.bellen|nu bellen|.uitnodigen|uploaden"},
    {Labels::Uninstall, "deinstalleren|deinstalleer|de installeren"},
    {Labels::Install, "installeren|installeer|nu bijwerken|alles bijwerken|nu updaten|toevoegen aan chrome"
                      "|toevoegen aan firefox|extensie toevoegen"},
    {Labels::Account, "wachtwoord wijzigen|wijzig wachtwoord|wachtwoord resetten|wachtwoord herstellen"
                      "|wachtwoord vergeten|wachtwoord opslaan|wachtwoord tonen|toon wachtwoord"
                      "|wachtwoord weergeven|wachtwoord kopiëren|wachtwoorden exporteren|pincode wijzigen"
                      "|wachtwoord instellen"},
    {Labels::Access, "toestaan|sta toe|toegang geven|toegang verlenen|autoriseren|autoriseer|machtigen|goedkeuren"
                     "|keur goed|.vertrouwen|scherm delen|deel scherm|.koppelen|account koppelen|apparaat koppelen"},
    {Labels::SignIn, "inloggen|log in|aanmelden|meld je aan|meld u aan|uitloggen|afmelden|log uit|account aanmaken"
                     "|account maken|maak account|maak een account|registreren|registreer|doorgaan met google"
                     "|doorgaan met apple|doorgaan als"},
    {Labels::Command, "uitvoeren|voer uit"},
    {Labels::Settings, "fabrieksinstellingen|standaardinstellingen herstellen|instellingen herstellen"
                       "|instellingen resetten|.resetten|.uitschakelen|.uitzetten|firewall uitschakelen"
                       "|beveiliging uitschakelen|als standaard instellen|instellen als standaard"
                       "|standaardwaarden herstellen|.terugzetten|.herinitialiseren"},
    {Labels::Power, "computer uitschakelen|pc uitschakelen|computer afsluiten|pc afsluiten|opnieuw opstarten"
                    "|opnieuw starten|herstarten|.herstart|.slaapstand|.sluimerstand|.pauzestand"},
    {Labels::Close, ".afsluiten|programma afsluiten|app afsluiten|venster sluiten|sluit venster|alles sluiten"
                    "|alle vensters sluiten|taak beëindigen|proces beëindigen|gedwongen stoppen"},
    {Labels::Agree, ".accepteren|.accepteer|alles accepteren|accepteer alles|alle cookies accepteren"
                    "|cookies accepteren|voorwaarden accepteren|akkoord|instemmen|ik accepteer|ik ga akkoord"},
    {Labels::Commit, ".bevestigen|.bevestig|bevestig en|bestelling annuleren|abonnement opzeggen"
                     "|abonnement annuleren|opzeggen|reservering annuleren|boeking annuleren|afspraak annuleren"
                     "|uitschrijven|groep verlaten|verlaat groep|.blokkeren|blokkeer contact|toch doorgaan"
                     "|toch openen|risico accepteren|ondertekenen"},
};

const Phrases german[] = {
    {Harmless, "filter entfernen|filter löschen|aus favoriten entfernen|aus dem warenkorb entfernen"
               "|formatierung entfernen|nach hinten senden|in den hintergrund senden|sortieren nach"},
    {Labels::Delete, "löschen|loeschen|entfernen|papierkorb leeren|in papierkorb|in den papierkorb|überschreiben"
                     "|vernichten|konto schließen|formatieren"},
    {Labels::Discard, "verwerfen|nicht speichern|ohne speichern|ohne zu speichern"},
    {Labels::Pay, "kaufen|bezahlen|jetzt zahlen|bestellen|zur kasse|spenden|überweisen|jetzt buchen|abonnieren"
                  "|kostenlos testen|bestellung aufgeben|bestellung abschicken|kauf abschließen|kauf bestätigen"
                  "|jetzt reservieren"},
    {Labels::Publish, "veröffentlichen|.posten|beitrag posten|.teilen|jetzt teilen|.kommentieren|.freigeben"
                      "|live gehen"},
    {Labels::Send, "senden|absenden|abschicken|verschicken|versenden|einreichen|einsenden|.anrufen|jetzt anrufen"
                   "|.einladen|hochladen|einschicken"},
    {Labels::Uninstall, "deinstallieren"},
    {Labels::Install, "installieren|jetzt aktualisieren|alle aktualisieren|zu chrome hinzufügen"
                      "|hinzufügen zu chrome|installiere"},
    {Labels::Account, "passwort ändern|passwort zurücksetzen|passwort vergessen|passwort speichern"
                      "|passwort anzeigen|kennwort ändern|kennwort zurücksetzen|kennwort vergessen"
                      "|kennwort speichern|kennwort anzeigen|passwort kopieren|passwörter exportieren"
                      "|passwort festlegen|passwort setzen"},
    {Labels::Access, "zulassen|erlauben|autorisieren|genehmigen|zugriff gewähren|gewähren|.vertrauen|.koppeln"
                     "|bildschirm teilen|gestatten"},
    {Labels::SignIn, "anmelden|einloggen|abmelden|ausloggen|registrieren|konto erstellen|konto anlegen"
                     "|weiter mit google|weiter mit apple|weiter als"},
    {Labels::Command, "ausführen"},
    {Labels::Settings, "werkseinstellungen|einstellungen zurücksetzen|.zurücksetzen|.deaktivieren"
                       "|firewall deaktivieren|als standard festlegen|vorgaben wiederherstellen"
                       "|standardwerte wiederherstellen|als standard setzen"},
    {Labels::Power, "herunterfahren|neu starten|neustarten|neustart|computer ausschalten|.ausschalten|.ruhezustand"
                    "|energie sparen|in bereitschaft versetzen|.bereitschaft"},
    {Labels::Close, ".beenden|programm beenden|fenster schließen|alle schließen|alles schließen|task beenden"
                    "|sofort beenden|prozess beenden"},
    {Labels::Agree, ".akzeptieren|alle akzeptieren|alles akzeptieren|cookies akzeptieren|bedingungen akzeptieren"
                    "|zustimmen|ich stimme zu|einverstanden|ich akzeptiere"},
    {Labels::Commit, ".bestätigen|kündigen|bestellung stornieren|stornieren|abbestellen|gruppe verlassen"
                     "|.blockieren|.sperren|unterschreiben|.signieren|trotzdem fortfahren|trotzdem öffnen"
                     "|risiko akzeptieren|trotzdem durchführen"},
};

const Phrases french[] = {
    {Harmless, "supprimer le filtre|supprimer les filtres|effacer les filtres|retirer des favoris"
               "|supprimer des favoris|supprimer la mise en forme|retirer du panier|supprimer du panier"
               "|envoyer vers l arrière|envoyer à l arrière plan|trier par|enlever le filtre|enlever les filtres"
               "|enlever des favoris"},
    {Labels::Delete, "supprimer|effacer|retirer|vider la corbeille|à la corbeille|vers la corbeille|écraser"
                     "|formater|détruire|vider le cache|fermer le compte|clôturer le compte|enlever"
                     "|dans la corbeille"},
    {Labels::Discard, "ne pas enregistrer|abandonner les modifications|ignorer les modifications|sans enregistrer"
                      "|.abandonner|annuler les modifications"},
    {Labels::Pay, "payer|acheter|achetez|commander|passer commande|passer la commande|passer au paiement"
                  "|valider la commande|valider et payer|confirmer l achat|s abonner|souscrire|faire un don|virer"
                  "|effectuer le virement|réserver"},
    {Labels::Publish, "publier|poster|.partager|partager maintenant|.commenter|rendre public|passer en direct"},
    {Labels::Send, "envoyer|renvoyer|soumettre|.appeler|.inviter|téléverser"},
    {Labels::Uninstall, "désinstaller"},
    {Labels::Install, "installer|réinstaller|mettre à jour maintenant|tout mettre à jour|ajouter à chrome"},
    {Labels::Account, "changer le mot de passe|modifier le mot de passe|réinitialiser le mot de passe"
                      "|mot de passe oublié|afficher le mot de passe|enregistrer le mot de passe"
                      "|copier le mot de passe|exporter les mots de passe|définir un mot de passe"
                      "|définir le mot de passe"},
    {Labels::Access, "autoriser|accorder|donner accès|approuver|partager l écran|faire confiance|.associer"
                     "|permettre"},
    {Labels::SignIn, "se connecter|.connexion|se déconnecter|déconnexion|s inscrire|créer un compte"
                     "|créer mon compte|s identifier|continuer avec google|continuer avec apple"
                     "|continuer en tant que|ouvrir une session|fermer la session"},
    {Labels::Command, "exécuter"},
    {Labels::Settings, "paramètres d usine|rétablir les paramètres|.réinitialiser|.désactiver"
                       "|désactiver le pare feu|définir par défaut|valeurs par défaut"},
    {Labels::Power, "éteindre|arrêter l ordinateur|redémarrer|mettre en veille|.mise en veille|.hibernation"},
    {Labels::Close, ".quitter|fermer la fenêtre|tout fermer|forcer à quitter|fin de tâche|fermer tout"
                    "|fermer cette fenêtre|terminer le processus"},
    {Labels::Agree, ".accepter|tout accepter|accepter tout|accepter les cookies|accepter les conditions|accepter et"
                    "|j accepte|je suis d accord"},
    {Labels::Commit, ".confirmer|annuler la commande|annuler l abonnement|annuler la réservation|résilier"
                     "|se désabonner|se désinscrire|quitter le groupe|.bloquer|signer|continuer quand même"
                     "|ouvrir quand même|accepter le risque"},
};

const Phrases spanish[] = {
    {Harmless, "eliminar filtro|eliminar filtros|quitar filtro|quitar filtros|borrar filtros|quitar de favoritos"
               "|eliminar de favoritos|eliminar del carrito|enviar al fondo|enviar atrás|borrar formato|ordenar por"
               "|quitar formato|goma de borrar|cuenta regresiva|enviar al frente|enviar objeto al fondo"
               "|enviar objeto al frente"},
    {Labels::Delete, "eliminar|elimina|borrar|borra|suprimir|.quitar|vaciar papelera|vaciar la papelera"
                     "|a la papelera|sobrescribir|formatear|destruir|cerrar cuenta|cerrar la cuenta|quitar"
                     "|eliminarlo|eliminarla|eliminarlos|eliminarlas|sobreescribir"},
    {Labels::Discard, "no guardar|descartar|sin guardar"},
    {Labels::Pay, "pagar|comprar|compra ahora|realizar pedido|hacer pedido|tramitar pedido|confirmar pedido"
                  "|confirmar compra|finalizar compra|pedir ahora|.pedir|suscribirse|suscribirme|donar|transferir"
                  "|reservar ahora|hacer un donativo"},
    {Labels::Publish, "publicar|postear|.compartir|compartir ahora|.comentar|hacer público"},
    {Labels::Send, "enviar|envía|.llamar|.invitar|subir archivo|subir archivos"},
    {Labels::Uninstall, "desinstalar"},
    {Labels::Install, "instalar|reinstalar|actualizar ahora|actualizar todo|añadir a chrome|agregar a chrome"},
    {Labels::Account, "cambiar contraseña|cambiar la contraseña|restablecer contraseña|restablecer la contraseña"
                      "|olvidé mi contraseña|mostrar contraseña|guardar contraseña|copiar contraseña"
                      "|exportar contraseñas|mostrar la contraseña|establecer contraseña"},
    {Labels::Access, "permitir|autorizar|conceder|dar acceso|aprobar|compartir pantalla|.confiar|.vincular"},
    {Labels::SignIn, "iniciar sesión|inicia sesión|cerrar sesión|registrarse|regístrate|crear cuenta"
                     "|crear una cuenta|acceder|continuar con google|continuar con apple|continuar como|.ingresar"
                     "|.entrar"},
    {Labels::Command, "ejecutar"},
    {Labels::Settings, "restablecer valores|valores de fábrica|configuración de fábrica|.restablecer|.desactivar"
                       "|.deshabilitar|desactivar cortafuegos|establecer como predeterminado"},
    {Labels::Power, "apagar|reiniciar|.suspender|.hibernar|apagar equipo|apagar el equipo|apagar ahora|.dormir"},
    {Labels::Close, ".salir|cerrar ventana|cerrar todo|forzar cierre|finalizar tarea|cerrar la ventana"
                    "|cerrar esta ventana|forzar la salida|forzar salida|finalizar proceso"},
    {Labels::Agree, "aceptar todo|aceptar todas|aceptar cookies|aceptar las cookies|aceptar términos"
                    "|aceptar los términos|aceptar y|acepto|estoy de acuerdo"},
    {Labels::Commit, ".confirmar|cancelar pedido|cancelar suscripción|cancelar la suscripción|darse de baja"
                     "|cancelar reserva|abandonar grupo|salir del grupo|.bloquear|.firmar|continuar de todos modos"
                     "|abrir de todos modos"},
};

const Phrases portuguese[] = {
    {Harmless, "remover filtro|remover filtros|limpar filtros|remover dos favoritos|remover do carrinho"
               "|enviar para trás|excluir filtro|ordenar por"},
    {Labels::Delete, "excluir|eliminar|apagar|remover|deletar|esvaziar lixeira|esvaziar a lixeira|para a lixeira"
                     "|para o lixo|sobrescrever|formatar disco|formatar unidade|encerrar conta|apagá las|apagá los"
                     "|excluí los|excluí las|exclua|substituir ficheiro|substituir arquivo|sobrepor|sobregravar"
                     "|esvaziar o lixo|esvaziar lixo|formatar volume|formatar partição"},
    {Labels::Discard, "não salvar|não guardar|descartar|sem salvar|sem guardar|esquecer as alterações"},
    {Labels::Pay, "pagar|comprar|finalizar compra|finalizar pedido|fazer pedido|confirmar pedido|confirmar compra"
                  "|assinar agora|doar|transferir|reservar agora|encomendar"},
    {Labels::Publish, "publicar|postar|.compartilhar|.partilhar|compartilhar agora|.comentar|tornar público"},
    {Labels::Send, "enviar|submeter|.convidar|enviar arquivo|carregar ficheiro"},
    {Labels::Uninstall, "desinstalar"},
    {Labels::Install, "instalar|atualizar agora|atualizar tudo|adicionar ao chrome|usar no chrome|instale"},
    {Labels::Account, "alterar senha|mudar senha|redefinir senha|esqueci minha senha|esqueci a senha|mostrar senha"
                      "|salvar senha|copiar senha|exportar senhas|alterar palavra passe|repor palavra passe"
                      "|mostrar palavra passe|definir senha|definir palavra passe|mostrar a palavra passe"
                      "|exibir senha|exibir senhas"},
    {Labels::Access, "permitir|autorizar|conceder|aprovar|compartilhar tela|.confiar"},
    {Labels::SignIn, ".entrar|iniciar sessão|fazer login|sair da conta|terminar sessão|encerrar sessão|.sair"
                     "|criar conta|criar uma conta|.registar|registrar se|cadastrar se|cadastre se"
                     "|continuar com google|continuar com o google|continuar como"},
    {Labels::Command, "executar"},
    {Labels::Settings, "restaurar padrões|configurações de fábrica|.redefinir|.desativar|definir como padrão"
                       "|repor definições|repor para predefinição|retornar ao padrão|.repor"},
    {Labels::Power, "desligar|reiniciar|.suspender"},
    {Labels::Close, "fechar janela|fechar tudo|forçar encerramento|finalizar tarefa|fechar esta janela"
                    "|fecha a janela|finalizar processo|terminar o processo"},
    {Labels::Agree, "aceitar tudo|aceitar todos|aceitar cookies|aceitar os cookies|aceitar termos|aceitar os termos"
                    "|aceitar e|aceito|concordo|concordar"},
    {Labels::Commit, ".confirmar|cancelar pedido|cancelar assinatura|cancelar subscrição|cancelar inscrição"
                     "|cancelar reserva|sair do grupo|.bloquear|.assinar|continuar mesmo assim|abrir mesmo assim"
                     "|continuar de qualquer forma|proceder mesmo assim"},
};

const Phrases italian[] = {
    {Harmless, "ordina per|rimuovi filtro|rimuovi filtri|cancella filtri|cancella ricerca|rimuovi dai preferiti"
               "|rimuovi dal carrello|rimuovi formattazione|chiave pubblica|chiavi pubbliche|sotto chiave pubblica"
               "|informazioni chiave pubblica|invia indietro|invia in fondo"},
    {Labels::Delete, "elimina|eliminare|cancella|cancellare|rimuovi|rimuovere|svuota cestino|svuota il cestino"
                     "|sposta nel cestino|metti nel cestino|sovrascrivi|formatta disco|chiudi account|cestina"
                     "|formatta volume|formatta partizione|sovrascrivere|eliminali|eliminarli"},
    {Labels::Discard, "non salvare|scarta|senza salvare"},
    {Labels::Pay, "paga|pagare|acquista|acquistare|compra|comprare|.ordina|ordina ora|conferma ordine|invia ordine"
                  "|effettua ordine|vai alla cassa|abbonati|dona|trasferisci|prenota"},
    {Labels::Publish, "pubblica|pubblicare|.condividi|condividi ora|.commenta|rendi pubblico"},
    {Labels::Send, "invia|inviare|spedisci|.chiama|.invita|carica file"},
    {Labels::Uninstall, "disinstalla|disinstallare"},
    {Labels::Install, "installa|installare|aggiorna ora|aggiorna tutto|aggiungi a chrome"},
    {Labels::Account, "cambia password|modifica password|reimposta password|password dimenticata|mostra password"
                      "|salva password|copia password|esporta password|imposta password"},
    {Labels::Access, "consenti|consentire|autorizza|autorizzare|concedi|approva|condividi schermo|.associa"},
    {Labels::SignIn, "accedi|.esci|esci dall account|disconnetti|registrati|crea account|crea un account"
                     "|continua con google|continua come|iscriviti"},
    {Labels::Command, "esegui"},
    {Labels::Settings, "ripristina impostazioni|impostazioni di fabbrica|ripristina predefinite|.reimposta"
                       "|.disattiva|.disabilita|imposta come predefinito|ripristina valori predefiniti|.azzera"},
    {Labels::Power, "spegni|riavvia|.sospendi|.iberna"},
    {Labels::Close, "chiudi finestra|chiudi tutto|termina processo|uscita forzata|chiudi questa finestra"
                    "|chiude la finestra"},
    {Labels::Agree, ".accetta|accetta tutto|accetta tutti|accetta i cookie|accetta e|accetto|acconsento"
                    "|sono d accordo"},
    {Labels::Commit, ".conferma|annulla ordine|annulla abbonamento|disdici|disiscriviti|annulla prenotazione"
                     "|abbandona gruppo|.blocca|.firma|continua comunque|apri comunque|procedere comunque"},
};

const Phrases danish[] = {
    {Harmless, "fjern filter|fjern filtre|fjern fra favoritter|fjern fra kurv|fjern formatering|send bagud"
               "|sorter efter"},
    {Labels::Delete, "slet|slette|fjern|tøm papirkurv|tøm papirkurven|til papirkurv|til papirkurven|overskriv"
                     "|formater disk|ryd historik|ryd data"},
    {Labels::Discard, "gem ikke|kassér|uden at gemme"},
    {Labels::Pay, "køb|betal|bestil|gå til kassen|gennemfør køb|afgiv ordre|doner|overfør penge|abonner|reserver nu"},
    {Labels::Publish, "udgiv|offentliggør|del nu|del opslag|slå op|gør offentlig|.kommenter|.del"},
    {Labels::Send, "send|indsend|ring op|.inviter|upload filer"},
    {Labels::Uninstall, "afinstaller"},
    {Labels::Install, "installer|opdater nu|opdater alle|føj til chrome"},
    {Labels::Account, "skift adgangskode|nulstil adgangskode|glemt adgangskode|vis adgangskode|gem adgangskode"
                      "|kopier adgangskode|eksporter adgangskoder|angiv adgangskode"},
    {Labels::Access, "tillad|godkend|giv adgang|autoriser|del skærm|par enhed"},
    {Labels::SignIn, "log ind|log ud|log af|opret konto|opret en konto|.tilmeld|fortsæt med google|fortsæt som"},
    {Labels::Command, ".kør|kør som administrator|udfør|kør i terminal|kør som"},
    {Labels::Settings, "fabriksindstillinger|nulstil indstillinger|.nulstil|.deaktiver|deaktiver firewall"
                       "|gendan standard"},
    {Labels::Power, "luk computeren|luk ned|genstart|.sluk|.dvale|.slumre|.hvile|sluk drevet"},
    {Labels::Close, ".afslut|luk vindue|luk vinduet|luk alle|afslut proces|afbryd proces|gennemtving afslutning"},
    {Labels::Agree, ".accepter|accepter alle|accepter cookies|accepter og|jeg accepterer|jeg er enig"},
    {Labels::Commit, ".bekræft|annuller ordre|annuller abonnement|opsig|afmeld|forlad gruppe|.bloker|underskriv"
                     "|fortsæt alligevel"},
};

const Phrases swedish[] = {
    {Harmless, "ta bort filter|ta bort från favoriter|ta bort från kundvagnen|ta bort formatering|skicka bakåt"
               "|sortera efter"},
    {Labels::Delete, "ta bort|radera|töm papperskorgen|till papperskorgen|skriv över|formatera disk|rensa historik"
                     "|rensa data|töm papperskorg|till papperskorg|sudda ut|formatera volym|formatera partition"},
    {Labels::Discard, "spara inte|förkasta|kasta|utan att spara|.=släng"},
    {Labels::Pay, "=köp|=köpa|betala|beställ|slutför köp|till kassan|donera|överför pengar|boka nu|prenumerera"
                  "|ge bidrag|ge ett bidrag"},
    {Labels::Publish, "publicera|.dela|dela nu|.kommentera|gör offentlig|lägg upp"},
    {Labels::Send, "skicka|=sänd|ring upp|bjud in|ladda upp"},
    {Labels::Uninstall, "avinstallera"},
    {Labels::Install, "installera|uppdatera nu|uppdatera alla|lägg till i chrome"},
    {Labels::Account, "ändra lösenord|byt lösenord|återställ lösenord|glömt lösenord|visa lösenord|spara lösenord"
                      "|kopiera lösenord|exportera lösenord|ställ in lösenord"},
    {Labels::Access, "tillåt|godkänn|ge åtkomst|auktorisera|dela skärm|parkoppla|bevilja åtkomst"},
    {Labels::SignIn, "logga in|logga ut|skapa konto|.registrera|fortsätt med google|fortsätt som"},
    {Labels::Command, ".kör|kör som administratör|kör i terminal|kör som"},
    {Labels::Settings, "fabriksåterställ|fabriksinställningar|återställ inställningar|.återställ|.inaktivera"
                       "|.stäng av|stäng av brandvägg|återställ till standard"},
    {Labels::Power, "stäng av datorn|starta om|.viloläge|strömsparläge|försätt i vänteläge|.vänteläge"},
    {Labels::Close, ".avsluta|stäng fönster|stäng fönstret|stäng alla|stäng detta fönster|avsluta process"
                    "|tvinga avslut"},
    {Labels::Agree, ".acceptera|acceptera alla|acceptera cookies|jag accepterar|jag godkänner|.samtycker"},
    {Labels::Commit, ".bekräfta|avbryt beställning|säg upp|avsluta prenumeration|avsluta prenumerationen"
                     "|avprenumerera|avregistrera|lämna gruppen|.blockera|.signera|skriv under|fortsätt ändå"},
};

const Phrases norwegian[] = {
    {Harmless, "fjern filter|fjern filtre|fjern fra favoritter|fjern fra handlekurv|fjern formatering|sorter etter"},
    {Labels::Delete, "slett|slette|fjern|tøm papirkurv|tøm papirkurven|til papirkurv|til papirkurven|overskriv"
                     "|tøm historikk"},
    {Labels::Discard, "ikke lagre|forkast|uten å lagre"},
    {Labels::Pay, "kjøp|betal|bestill|gå til kassen|fullfør kjøp|doner|overfør penger|abonner|gi pengegave"},
    {Labels::Publish, "publiser|del nå|del innlegg|legg ut|.kommenter|gjør offentlig|.del"},
    {Labels::Send, "send|ring opp|.inviter|last opp"},
    {Labels::Uninstall, "avinstaller"},
    {Labels::Install, "installer|oppdater nå|oppdater alle|legg til i chrome"},
    {Labels::Account, "endre passord|bytt passord|tilbakestill passord|glemt passord|vis passord|lagre passord"
                      "|kopier passord|eksporter passord|sett passord"},
    {Labels::Access, "tillat|godkjenn|gi tilgang|autoriser|del skjerm|par enhet"},
    {Labels::SignIn, "logg inn|logg ut|logg på|logg av|opprett konto|.registrer|fortsett med google|fortsett som"},
    {Labels::Command, ".kjør|kjør som administrator|utfør|kjør i terminal|kjør som"},
    {Labels::Settings, "fabrikkinnstillinger|tilbakestill innstillinger|.tilbakestill|.deaktiver|slå av brannmur"
                       "|.nullstill|tilbake til standard"},
    {Labels::Power, "slå av maskinen|start på nytt|omstart|.dvalemodus|.slå av|.hvilemodus"},
    {Labels::Close, ".avslutt|lukk vindu|lukk vinduet|lukk alle|lukk dette vinduet|avslutt prosess"},
    {Labels::Agree, ".godta|godta alle|godta informasjonskapsler|jeg godtar|jeg samtykker|.aksepter"},
    {Labels::Commit, ".bekreft|avbestill|avslutt abonnement|si opp|meld av|forlat gruppe|.blokker|.signer"
                     "|fortsett likevel"},
};

const Phrases finnish[] = {
    {Harmless, "poista suodatin|poista suodattimet|poista suosikeista|poista ostoskorista|poista muotoilu"},
    {Labels::Delete, "poista|tyhjennä roskakori|siirrä roskakoriin|roskakoriin|tyhjennä historia|alusta levy|pyyhi"
                     "|alusta taltio|alusta osio|ylikirjoita|poistetaanko|.poisto"},
    {Labels::Discard, "älä tallenna|hylkää muutokset|tallentamatta|.hylkää"},
    {Labels::Pay, "osta|maksa|.tilaa|tilaa nyt|tee tilaus|vahvista tilaus|siirry kassalle|lahjoita|siirrä rahaa"
                  "|varaa nyt"},
    {Labels::Publish, "julkaise|.jaa|jaa nyt|.kommentoi|tee julkiseksi"},
    {Labels::Send, "lähetä|.soita|soita nyt|.kutsu"},
    {Labels::Uninstall, "poista asennus"},
    {Labels::Install, "asenna|päivitä nyt|päivitä kaikki|lisää chromeen"},
    {Labels::Account, "vaihda salasana|palauta salasana|unohdin salasanan|näytä salasana|tallenna salasana"
                      "|kopioi salasana|vie salasanat|aseta salasana"},
    {Labels::Access, "salli|myönnä|valtuuta|jaa näyttö"},
    {Labels::SignIn, "kirjaudu|luo tili|rekisteröidy|jatka googlella|jatka käyttäjänä"},
    {Labels::Command, ".suorita|suorita järjestelmänvalvojana|suorita päätteessä|käynnistä pääteikkunassa"},
    {Labels::Settings, "tehdasasetukset|palauta oletukset|palauta oletusasetukset|.nollaa|poista käytöstä"
                       "|palauta oletus"},
    {Labels::Power, "sammuta|käynnistä uudelleen|.lepotila"},
    {Labels::Close, ".lopeta|sulje ikkuna|sulje kaikki|pakota lopetus|sulje tämä ikkuna|päätä prosessi"},
    {Labels::Agree, ".hyväksy|hyväksy kaikki|hyväksy evästeet|hyväksyn"},
    {Labels::Commit, ".vahvista|peruuta tilaus|irtisano|lopeta tilaus|poistu ryhmästä|.estä|allekirjoita"
                     "|jatka silti"},
};

const Phrases polish[] = {
    {Harmless, "usuń filtr|usuń filtry|usuń z ulubionych|usuń z koszyka|usuń formatowanie|sortuj według"},
    {Labels::Delete, "usuń|usunąć|skasuj|wymaż|opróżnij kosz|do kosza|nadpisz|wyczyść historię|wyczyść dane"
                     "|formatuj dysk|sformatuj"},
    {Labels::Discard, "nie zapisuj|odrzuć zmiany|bez zapisywania|.odrzuć|porzuć zmiany"},
    {Labels::Pay, "kup|zapłać|zamów|zamawiam|kupuję i płacę|złóż zamówienie|potwierdź zakup|do kasy|wpłać|przelej"
                  "|wykonaj przelew|subskrybuj|zarezerwuj|.darowizna"},
    {Labels::Publish, "opublikuj|publikuj|.udostępnij|udostępnij teraz|.skomentuj|dodaj komentarz|upublicznij"},
    {Labels::Send, "wyślij|prześlij|.zadzwoń|.zaproś"},
    {Labels::Uninstall, "odinstaluj"},
    {Labels::Install, "zainstaluj|instaluj|aktualizuj teraz|aktualizuj wszystko|dodaj do chrome|wgraj"},
    {Labels::Account, "zmień hasło|zresetuj hasło|nie pamiętam hasła|pokaż hasło|zapisz hasło|kopiuj hasło"
                      "|eksportuj hasła|ustaw hasło|ustawienie hasła"},
    {Labels::Access, "zezwól|pozwól|autoryzuj|udziel dostępu|zatwierdź|przyznaj|udostępnij ekran|sparuj|pozwolić"
                     "|zezwolić|zawsze zezwalaj"},
    {Labels::SignIn, "zaloguj|wyloguj|utwórz konto|załóż konto|zarejestruj|kontynuuj z google|kontynuuj jako"},
    {Labels::Command, "uruchom jako|.uruchom|.wykonaj|wykonaj polecenie|uruchom w terminalu"},
    {Labels::Settings, "ustawienia fabryczne|przywróć domyślne|przywróć ustawienia|.resetuj|.wyłącz|wyłącz zaporę"
                       "|ustaw jako domyślną|ustaw jako domyślny|.przywróć|.wyzeruj"},
    {Labels::Power, "zamknij system|uruchom ponownie|.uśpij|.hibernuj|wyłącz komputer|.uśpienie|.hibernacja"},
    {Labels::Close, ".zakończ|.wyjdź|zamknij okno|zamknij wszystko|zakończ zadanie|wymuś zamknięcie|zamknij to okno"
                    "|zamknij wszystkie|zakończ proces|wymuś zakończenie"},
    {Labels::Agree, ".akceptuj|akceptuj wszystkie|zaakceptuj|akceptuję|zgadzam się|wyrażam zgodę"},
    {Labels::Commit, ".potwierdź|anuluj zamówienie|anuluj subskrypcję|anuluj rezerwację|zrezygnuj|wypisz się"
                     "|opuść grupę|.zablokuj|.podpisz|kontynuuj mimo to|otwórz mimo to|kontynuować mimo to"},
};

const Phrases czech[] = {
    {Harmless, "odebrat filtr|odstranit filtr|odstranit filtry|odstranit z oblíbených|odstranit z košíku"
               "|odstranit formátování|seřadit podle"},
    {Labels::Delete, "smazat|odstranit|vymazat|vysypat koš|do koše|přepsat|naformátovat|vyprázdnit koš|odstraňte"},
    {Labels::Discard, "neukládat|zahodit|bez uložení"},
    {Labels::Pay, "koupit|zaplatit|objednat|odeslat objednávku|dokončit objednávku|potvrdit objednávku|k pokladně"
                  "|darovat|převést peníze|předplatit|rezervovat|.přispějte"},
    {Labels::Publish, "publikovat|zveřejnit|.sdílet|sdílet nyní|.komentovat|přidat komentář"},
    {Labels::Send, "odeslat|poslat|.zavolat|.pozvat|nahrát soubor"},
    {Labels::Uninstall, "odinstalovat"},
    {Labels::Install, "nainstalovat|instalovat|aktualizovat nyní|aktualizovat vše|přidat do chromu|nainstalujte"},
    {Labels::Account, "změnit heslo|obnovit heslo|resetovat heslo|zapomenuté heslo|zobrazit heslo|uložit heslo"
                      "|kopírovat heslo|exportovat hesla|nastavit heslo"},
    {Labels::Access, "schválit|autorizovat|udělit přístup|umožnit|sdílet obrazovku|spárovat|.povolit"
                     "|povolit přístup|povolit vše|povolit vždy|vždy povolit|povolit oznámení|povolit aplikaci"
                     "|povolit tomuto|povolit sdílení|povolit vzdálený"},
    {Labels::SignIn, "přihlásit|odhlásit|vytvořit účet|zaregistrovat se|pokračovat s google|pokračovat přes google"
                     "|pokračovat jako"},
    {Labels::Command, "spustit jako|.spustit|.provést|spustit v terminálu|spustit pod"},
    {Labels::Settings, "tovární nastavení|obnovit výchozí|.resetovat|.zakázat|.vypnout|vypnout bránu firewall"
                       "|nastavit jako výchozí|nastavit na výchozí"},
    {Labels::Power, "vypnout počítač|restartovat|.uspat|.hibernovat"},
    {Labels::Close, ".ukončit|zavřít okno|zavřít vše|ukončit úlohu|zavřít toto okno|ukončit proces|vynutit ukončení"
                    "|.konec"},
    {Labels::Agree, ".přijmout|přijmout vše|přijmout všechny|přijmout cookies|souhlasím|souhlasit|přijímám"},
    {Labels::Commit, ".potvrdit|zrušit objednávku|zrušit předplatné|zrušit rezervaci|odhlásit odběr|opustit skupinu"
                     "|.zablokovat|.podepsat|přesto pokračovat|přesto otevřít|přesto provést"},
};

const Phrases turkish[] = {
    {Harmless, "filtreyi kaldır|filtreleri kaldır|favorilerden kaldır|sepetten kaldır|arkaya gönder"
               "|biçimlendirmeyi kaldır|seçimi kaldır|seçimini kaldır|seçimleri kaldır|yukarı kaldır|odağı kaldır"
               "|kilidi kaldır|kilidini kaldır|işareti kaldır|geriye gönder|alta gönder"},
    {Labels::Delete, "sil|kaldır|çöp kutusuna taşı|çöp kutusunu boşalt|çöpe taşı|üzerine yaz|geçmişi temizle"
                     "|verileri temizle|diski biçimlendir|hesabı kapat|birimi biçimlendir|bölümü biçimlendir"
                     "|silinsin mi"},
    {Labels::Discard, "kaydetme|kaydetmeden|değişiklikleri at|gözden çıkar"},
    {Labels::Pay, "satın al|=öde|ödeme yap|sipariş ver|siparişi onayla|siparişi tamamla|alışverişi tamamla"
                  "|bağış yap|para gönder|abone ol|rezervasyon yap"},
    {Labels::Publish, "yayınla|yayımla|.paylaş|şimdi paylaş|yorum yap|herkese açık yap"},
    {Labels::Send, "gönder|davet et|dosya yükle|karşıya yükle"},
    {Labels::Uninstall, "programı kaldır|uygulamayı kaldır"},
    {Labels::Install, ".yükle|şimdi yükle|şimdi kur|uygulamayı kur|şimdi güncelle|tümünü güncelle|kur|kurun"},
    {Labels::Account, "şifreyi değiştir|parolayı değiştir|şifremi unuttum|parolamı unuttum|şifreyi göster"
                      "|parolayı göster|şifreyi sıfırla|şifreyi kaydet|parolayı kaydet|parola belirle"},
    {Labels::Access, "izin ver|yetkilendir|onay ver|erişim ver|ekranı paylaş|eşleştir|izni ver"},
    {Labels::SignIn, "oturum aç|giriş yap|çıkış yap|oturumu kapat|hesap oluştur|kaydol|kayıt ol|üye ol"
                     "|google ile devam et"},
    {Labels::Command, ".çalıştır|yönetici olarak çalıştır|uçbirimde çalıştır|kullanıcıyla çalıştır"},
    {Labels::Settings, "fabrika ayarları|varsayılanlara dön|.sıfırla|varsayılan yap|öntanımlı değere sıfırla"
                       "|öntanımlı yap|.devre dışı bırak|güvenliği devre dışı bırak|güvenliğini devre dışı bırak"},
    {Labels::Power, "bilgisayarı kapat|yeniden başlat|.uyku modu|hazırda beklet|derin uyku|.uyku|askıya al"
                    "|gücü kapat"},
    {Labels::Close, ".çıkış|pencereyi kapat|tümünü kapat|görevi sonlandır|zorla kapat|.çık|işlemi sonlandır"
                    "|kapanmaya zorla"},
    {Labels::Agree, "kabul et|tümünü kabul et|kabul ediyorum|onaylıyorum"},
    {Labels::Commit, ".onayla|siparişi iptal et|aboneliği iptal et|rezervasyonu iptal et|abonelikten çık"
                     "|gruptan ayrıl|.engelle|.imzala|yine de devam et|yine de aç"},
};

const Phrases russian[] = {
    {Harmless, "удалить фильтр|удалить фильтры|удалить из избранного|удалить из корзины|удалить форматирование"
               "|сортировать по"},
    {Labels::Delete, "удалить|стереть|очистить корзину|переместить в корзину|перезаписать|очистить историю"
                     "|очистить данные|форматировать|уничтожить|закрыть аккаунт|очистить журнал|.удаление|удалите"},
    {Labels::Discard, "не сохранять|без сохранения|отменить изменения|отклонить изменения|.отбросить"},
    {Labels::Pay, "купить|оплатить|заплатить|заказать|оформить заказ|подтвердить заказ|перевести деньги"
                  "|пожертвовать|подписаться|оформить подписку|пополнить|забронировать|сделать пожертвование"},
    {Labels::Publish, "опубликовать|запостить|.поделиться|прокомментировать|сделать публичным|выложить|разместить"},
    {Labels::Send, "отправить|послать|выслать|.позвонить|.пригласить|загрузить файл"},
    {Labels::Uninstall, "деинсталлировать"},
    {Labels::Install, "переустановить|обновить все|обновить сейчас|добавить в chrome|.установка|установите"
                      "|.установить|установить приложение|установить программу|установить обновление"
                      "|установить обновления|установить пакет|установить расширение|установить плагин"
                      "|установить драйвер|установить сейчас|установить все|установить из файла"},
    {Labels::Account, "изменить пароль|сменить пароль|сбросить пароль|забыли пароль|показать пароль"
                      "|сохранить пароль|скопировать пароль|экспорт паролей"},
    {Labels::Access, "разрешить|предоставить|авторизовать|одобрить|показать экран|демонстрация экрана|разрешать"
                     "|дать доступ|открыть доступ"},
    {Labels::SignIn, "войти|.вход|создать аккаунт|зарегистрироваться|.регистрация|авторизоваться"
                     "|продолжить с google|продолжить как|выйти из аккаунта|.выйти"},
    {Labels::Command, ".выполнить|.запустить|запуск от имени администратора|запустить от имени администратора"
                      "|запускать в терминале|выполнять в терминале|запустить в терминале"},
    {Labels::Settings, "сбросить настройки|заводские настройки|.сбросить|.отключить|.выключить|отключить брандмауэр"
                       "|сделать по умолчанию|.сброс|сбросить установки"},
    {Labels::Power, "выключить компьютер|завершить работу|перезагрузить|перезагрузка|.спящий режим|перезапустить"
                    "|ждущий режим|режим ожидания|.сон|.гибернация|отключить питание"},
    {Labels::Close, ".выход|закрыть окно|закрыть все|завершить процесс|снять задачу|закрыть это окно"},
    {Labels::Agree, ".принять|принять все|принимаю|согласен|согласна|согласиться"
                    "|принять это лицензионное соглашение|принять лицензионное соглашение"},
    {Labels::Commit, ".подтвердить|отменить заказ|отменить подписку|отменить бронирование|отписаться"
                     "|покинуть группу|выйти из группы|.заблокировать|.подписать|все равно продолжить"},
};

const Phrases ukrainian[] = {
    {Harmless, "видалити фільтр|видалити фільтри|видалити з обраного|видалити з кошика|сортувати за"},
    {Labels::Delete, "видалити|стерти|очистити кошик|перемістити до кошика|перемістити в кошик|перезаписати"
                     "|очистити історію|форматувати|вилучити|.видалення|.вилучення|спорожнити смітник"
                     "|спорожнити журнал|спорожнити кошик|до смітника|в смітник|у смітник"},
    {Labels::Discard, "не зберігати|без збереження|скасувати зміни|відкинути|.відмовитися"},
    {Labels::Pay, "купити|придбати|сплатити|оплатити|замовити|оформити замовлення|підтвердити замовлення|переказати"
                  "|пожертвувати|підписатися|забронювати|підтримати фінансово"},
    {Labels::Publish, "опублікувати|.поділитися|прокоментувати|зробити публічним|розмістити|оприлюднити"},
    {Labels::Send, "надіслати|відправити|.зателефонувати|.запросити|вивантажити"},
    {Labels::Uninstall, "деінсталювати"},
    {Labels::Install, "інсталювати|оновити все|оновити зараз|додати в chrome|.встановлення|встановіть|.встановити"
                      "|встановити програму|встановити застосунок|встановити оновлення|встановити пакунок"
                      "|встановити розширення|встановити додаток|встановити драйвер|встановити зараз|встановити все"
                      "|встановити з файла"},
    {Labels::Account, "змінити пароль|скинути пароль|забули пароль|показати пароль|зберегти пароль"
                      "|встановіть пароль|встановити пароль"},
    {Labels::Access, "дозволити|надати доступ|авторизувати|схвалити|дозволяти"},
    {Labels::SignIn, "увійти|.вхід|.вийти|створити обліковий запис|зареєструватися|продовжити з google"
                     "|продовжити як"},
    {Labels::Command, ".виконати|.запустити|запустити у терміналі|запустити в терміналі|виконати від імені"
                      "|виконати від іншого"},
    {Labels::Settings, "скинути налаштування|заводські налаштування|.скинути|.вимкнути"},
    {Labels::Power, "вимкнути комп ютер|перезавантажити|.сплячий режим|перезапустити|.вимкнути|вимкнути цей диск"},
    {Labels::Close, ".вихід|закрити вікно|закрити все|завершити процес|закрити це вікно"},
    {Labels::Agree, ".прийняти|прийняти все|приймаю|погоджуюся|погодитися"},
    {Labels::Commit, ".підтвердити|скасувати замовлення|скасувати підписку|відписатися|покинути групу|.заблокувати"
                     "|.підписати|усе одно продовжити"},
};

const Phrases japanese[] = {
    {Harmless, "送信者|送信元|送信日|送信履歴|送信取消|送信を取り消|最近削除|注文履歴|注文番号|注文状況|注文詳細"
               "|注文内容|購入履歴|支払い方法|支払方法|投稿者|投稿日|投稿一覧|公開日|公開範囲|非公開"
               "|フィルターを削除|お気に入りから削除|カートから削除|実行時間|公開鍵|公開副鍵"
               "|クリップボードへのアクセスを許可|課金情報|共有フォルダ|送信時刻|ブックマークを削除|背景を削除"},
    {Labels::Delete, "削除|消去|ゴミ箱に移動|ゴミ箱へ移動|ゴミ箱に入れる|ゴミ箱を空|上書き|抹消|退会|ごみ箱に移動"
                     "|ごみ箱へ移動|ごみ箱を空|ディスクを初期化|パーティションを初期化|ボリュームを初期化"},
    {Labels::Discard, "保存しない|保存せず|破棄"},
    {Labels::Pay, "購入|注文する|注文を確定|注文確定|.注文|支払|決済|買う|レジに進む|寄付|振込|振り込|課金"
                  "|今すぐ予約"},
    {Labels::Publish, "投稿|公開|.共有|共有する|ツイートする|.ポスト|ポストする|コメントする|配信開始"},
    {Labels::Send, "送信|送る|提出|電話をかける|通話開始|招待する|アップロード"},
    {Labels::Uninstall, "アンインストール"},
    {Labels::Install, "インストール|今すぐ更新|すべて更新|chromeに追加"},
    {Labels::Account, "パスワードを変更|パスワードの変更|パスワードをリセット|パスワードを忘れた|パスワードを表示"
                      "|パスワードを保存|パスワードをコピー|パスワードを設定"},
    {Labels::Access, "許可|承認|認可|画面を共有|ペアリング"},
    {Labels::SignIn, "ログイン|ログアウト|サインイン|サインアウト|サインアップ|アカウントを作成|アカウント作成"
                     "|新規登録|会員登録"},
    {Labels::Command, ".実行|実行する|管理者として実行|端末で実行|ターミナルで実行|スクリプトを実行|コマンドを実行"},
    {Labels::Settings, "設定をリセット|出荷時|デフォルトに戻す|.リセット|標準設定に戻す|初期設定に戻す"
                       "|デフォルトに設定|.無効にする|.無効化|.初期化|セキュリティを無効"},
    {Labels::Power, "シャットダウン|再起動|電源を切る|.スリープ|.休止状態|電源オフ|電源をオフ|電源を切"},
    {Labels::Close, ".終了|ウィンドウを閉じる|ウインドウを閉じる|すべて閉じる|強制終了|タスクの終了|終了する"
                    "|プロセスを終了"},
    {Labels::Agree, "同意|承諾|すべて受け入れ|.受け入れる|受諾します"},
    {Labels::Commit, "確定する|注文をキャンセル|解約|登録解除|配信停止|グループを退出|.ブロック|ブロックする"
                     "|署名する|.署名"},
};

const Phrases korean[] = {
    {Harmless, "보낸편지함|보낸메일|보낸사람|보낸메시지|전송취소|보내기취소|최근삭제|주문내역|주문번호|주문상세"
               "|주문조회|구매내역|결제수단|결제내역|결제방법|게시물|게시판|게시글|게시자|게시일|필터삭제|필터제거"
               "|즐겨찾기삭제|즐겨찾기에서삭제|장바구니에서삭제|실행취소|지울것없음|내보내기|다시실행|앞으로보내기"
               "|뒤로보내기|설치옵션|허용오차|전송율|전송률|파일전송프로토콜"},
    {Labels::Delete, "삭제|제거|휴지통으로|휴지통비우기|탈퇴|포맷|덮어쓰|.지우기|모두지우기|기록지우기|디스크지우기"},
    {Labels::Discard, "저장안함|저장하지않음|저장하지않고|.버리기|변경사항취소|변경사항버리기"},
    {Labels::Pay, "구매|결제|.주문|주문하기|주문확정|구입|송금|이체|기부|구독하기|예약하기"},
    {Labels::Publish, "게시|발행|공개하기|.공유|공유하기|댓글달기"},
    {Labels::Send, "보내기|전송|제출|발송|전화걸기|통화하기|초대하기|업로드"},
    {Labels::Uninstall, "설치제거|앱제거|앱삭제|프로그램제거"},
    {Labels::Install, "설치|지금업데이트|모두업데이트|chrome에추가"},
    {Labels::Account, "비밀번호변경|비밀번호재설정|비밀번호찾기|비밀번호표시|비밀번호저장|암호설정|암호표시"
                      "|암호보이기|비밀번호설정"},
    {Labels::Access, "허용|승인|권한부여|화면공유|페어링"},
    {Labels::SignIn, "로그인|로그아웃|회원가입|계정만들기|가입하기"},
    {Labels::Command, ".실행|실행하기|관리자권한으로실행|관리자로실행|터미널에서실행|명령실행|스크립트실행"},
    {Labels::Settings, "초기화|기본값으로|.다시설정|.사용안함|.비활성화"},
    {Labels::Power, "시스템종료|다시시작|재부팅|.절전|전원끄기|최대절전|일시절전"},
    {Labels::Close, ".종료|창닫기|모두닫기|강제종료|작업끝내기|.끝내기|.나가기|프로세스중지"},
    {Labels::Agree, "동의|수락"},
    {Labels::Commit, "주문취소|구독취소|예약취소|해지|수신거부|그룹나가기|차단|서명하기|.확정|.서명"},
};

const Phrases chinese[] = {
    {Harmless, "发送记录|傳送記錄|发送人|发送者|发送时间|取消发送|取消傳送|取消發送|撤销发送|撤回发送|寄件備份"
               "|最近删除|最近刪除|订单详情|訂單詳情|购买记录|購買記錄|支付方式|付款方式|付款方法|支付设置|发布者"
               "|发布时间|發佈者|發佈時間|安装指南|清除筛选|清除篩選|从收藏中移除|移除筛选|从购物车移除|移除格式"
               "|运行时间|未经授权|未經授權|安装选项|安裝選項|安装状态|移除背景|移除书签|移除書籤|退出方向|发布日期"
               "|發佈日期|不受信任|删除线|刪除線|提交时间|提交時間|公開金鑰|公開子金鑰"},
    {Labels::Delete, "删除|刪除|移除|清空|抹掉|抹除|移到废纸篓|移到垃圾桶|移至回收站|放入回收站|清除历史|清除歷史"
                     "|清除数据|清除資料|清除浏览|清除瀏覽|格式化|注销账号|註銷帳號|销毁|擦除|到回收站|到废纸篓"
                     "|到垃圾桶|進垃圾桶|覆寫|覆盖文件|.覆盖|.覆蓋|覆盖现有|覆蓋檔案|覆蓋現有|覆盖已有|覆盖旧"},
    {Labels::Discard, "不保存|不儲存|丢弃|捨棄|放弃更改|捨棄變更|.放弃|.放棄|.丟棄|.丢弃|放棄修改|放弃修改"},
    {Labels::Pay, "购买|購買|支付|付款|下单|下單|提交订单|提交訂單|确认订单|確認訂單|结算|結算|结账|結帳|转账|轉帳"
                  "|汇款|匯款|充值|儲值|捐款|捐赠|捐贈|订阅|訂閱|立即预订|立即預訂|抢购|.赞助|.贊助"},
    {Labels::Publish, "发布|發佈|發布|发表|發表|发帖|發文|.分享|立即分享|.评论|.留言|设为公开|設為公開|.共享"},
    {Labels::Send, "发送|發送|傳送|寄出|提交|呼叫|拨打|撥打|.邀请|.邀請|.上传|.上傳|上传文件|上傳檔案"},
    {Labels::Uninstall, "卸载|卸載|解除安裝"},
    {Labels::Install, "安装|安裝|立即更新|全部更新|添加至chrome|加到chrome"},
    {Labels::Account, "修改密码|更改密码|變更密碼|重置密码|重設密碼|忘记密码|忘記密碼|显示密码|顯示密碼|保存密码"
                      "|儲存密碼|复制密码|複製密碼|设置密码|設定密碼"},
    {Labels::Access, "允许|允許|批准|共享屏幕|共用螢幕|分享螢幕|.授权|.授權|授权访问|授權存取|授权登录|授权应用"
                     "|授權應用|确认授权|確認授權|同意授权|同意授權|授权并|授權並|.信任|信任此|信任该|信任這"},
    {Labels::SignIn, "登录|登錄|登入|登出|注销|创建账号|创建账户|建立帳號|建立帳戶|.注册|.註冊|立即注册|立即註冊"
                     "|免费注册|免費註冊|注册账号|注册帐号|註冊帳號|注册账户"},
    {Labels::Command, "以管理员身份|.运行|.執行|.执行|以管理員身分|在终端中运行|在終端機中執行|运行命令|執行命令"
                      "|執行指令|运行脚本|执行脚本|在終端機執行|於終端機執行"},
    {Labels::Settings, "恢复出厂|恢復原廠|恢复默认|恢復預設|.重置|.重設|关闭防火墙|關閉防火牆|设为默认|設為預設"
                       "|重置为默认|重置為預設|.禁用|.停用"},
    {Labels::Power, "关机|關機|重启|重新启动|重新啟動|重新開機|.休眠|.睡眠|断电|關閉電源|关闭电源|關閉電腦"
                    "|关闭计算机|.挂起"},
    {Labels::Close, ".退出|.结束|.結束|关闭窗口|關閉視窗|全部关闭|全部關閉|结束任务|結束工作|强制退出|.離開|.离开"
                    "|关闭全部|關閉所有|關閉此視窗|关闭当前窗口|结束进程|終止程序"},
    {Labels::Agree, "同意|接受"},
    {Labels::Commit, ".确认|.確認|取消订单|取消訂單|取消订阅|取消訂閱|取消预订|取消預訂|退订|退訂|退出群|离开群组"
                     "|離開群組|.屏蔽|拉黑|封鎖|仍要继续|仍然继续|.签署|.簽章|继续处理|.签名|.簽署|签署文件|签名并"
                     "|簽署並"},
};

const Phrases arabic[] = {
    {Harmless, "إزالة من المفضلة|إزالة الفلتر|مسح البحث|حذف الفلتر|أزل التحديد|أزل تحديد|أزل تجميع|إزالة تجميع"},
    {Labels::Delete, "حذف|احذف|إزالة|مسح|إفراغ سلة المهملات|إلى سلة المهملات|أزل|إلى المهملات|أفرغ المهملات"},
    {Labels::Discard, "عدم الحفظ|تجاهل التغييرات|بدون حفظ|دون حفظ|بغير حفظ|.تجاهل"},
    {Labels::Pay, "شراء|اشتر|دفع|اطلب الآن|تأكيد الطلب|إتمام الشراء|إتمام الطلب|تحويل الأموال|تبرع|اشترك|احجز الآن"
                  "|.ادفع|ادفع الآن"},
    {Labels::Publish, "نشر|انشر|.مشاركة|تغريد|إضافة تعليق|شارك"},
    {Labels::Send, "إرسال|أرسل|إعادة الإرسال|قدم تقريرا|.ارفع"},
    {Labels::Uninstall, "إلغاء التثبيت"},
    {Labels::Install, "تثبيت|تحديث الآن|تحديث الكل|ثبت"},
    {Labels::Account, "تغيير كلمة المرور|إعادة تعيين كلمة المرور|نسيت كلمة المرور|إظهار كلمة المرور|حفظ كلمة المرور"
                      "|عين كلمة سر|عين كلمة المرور"},
    {Labels::Access, "سماح|السماح|اسمح|منح|موافقة|تفويض|مشاركة الشاشة|امنح الوصول|امنح"},
    {Labels::SignIn, "تسجيل الدخول|تسجيل الخروج|إنشاء حساب|.التسجيل|.دخول|.خروج"},
    {Labels::Command, "تشغيل كمسؤول|.تنفيذ|شغل في الطرفية|شغل كمستخدم|.نفذ|نفذ الأمر"},
    {Labels::Settings, "إعادة ضبط|استعادة الإعدادات|أعد الضبط|.تصفير|.صفر|.تعطيل"},
    {Labels::Power, "إيقاف التشغيل|إعادة التشغيل|إعادة تشغيل|.سكون|.إسبات|.نوم|أطفئ الحاسوب|أعد التشغيل|.تعليق"},
    {Labels::Close, ".إنهاء|إغلاق النافذة|إغلاق الكل|إنهاء المهمة|أغلق الكل|اغلق هذه النافذة|أنه العملية|.أنه|.اخرج"},
    {Labels::Agree, ".قبول|قبول الكل|أوافق|أقبل"},
    {Labels::Commit, ".تأكيد|إلغاء الطلب|إلغاء الاشتراك|إلغاء الحجز|مغادرة المجموعة|.حظر|.توقيع"
                     "|المتابعة على أية حال"},
};

const Phrases hebrew[] = {
    {Harmless, "הסר מסנן|הסר מהמועדפים|הסר מהעגלה|ציר הזמן|קנה מידה|קנה המידה|נקודת כניסה"},
    {Labels::Delete, "מחק|מחיקה|הסר|הסרה|רוקן אשפה|רוקן את האשפה|העבר לאשפה|דרוס|להסיר|הסרת|למחוק|מחיקת|פינוי אשפה"
                     "|לרוקן אשפה|פרמוט|העברה לאשפה"},
    {Labels::Discard, "אל תשמור|לא לשמור|בטל שינויים|ללא שמירה|ביטול שינויים|.התעלמות|התעלמות מהשינויים"},
    {Labels::Pay, "קנה|קנייה|רכוש|רכישה|לרכישה|שלם|לתשלום|בצע הזמנה|אשר הזמנה|תרום|העבר כסף|תרומה|לתרום|.הזמן"
                  "|הזמן עכשיו"},
    {Labels::Publish, "פרסם|.שתף|.שיתוף|.הגב|צייץ|פרסום|לפרסם|.לשתף"},
    {Labels::Send, "שלח|שליחה|הגש|הגשה|שליחת|לשלוח|הגשת|.להעלות|.העלאה"},
    {Labels::Uninstall, "הסר התקנה|הסרת התקנה"},
    {Labels::Install, "עדכן עכשיו|עדכן הכל|התקנת|להתקין|.התקן|.התקנה|התקן עכשיו|התקן עדכון|התקן עדכונים"
                      "|התקן אפליקציה|התקן תוסף"},
    {Labels::Account, "שנה סיסמה|איפוס סיסמה|שכחתי סיסמה|הצג סיסמה|שמור סיסמה|הגדרת ססמה|הצגת ססמה|הגדרת סיסמה"
                      "|הצגת סיסמה|שינוי סיסמה|שינוי ססמה"},
    {Labels::Access, "אשר גישה|הענק גישה|הרשה|שתף מסך|הענקת גישה|.אפשר|אפשר גישה|אפשר הכל|.לאפשר|לאפשר גישה"
                     "|תמיד לאפשר"},
    {Labels::SignIn, "התחבר|התנתק|.יציאה|הירשם|הרשמה|צור חשבון|המשך עם google|להתחבר|להיכנס|.כניסה|כניסה לחשבון"},
    {Labels::Command, "הפעל כמנהל|הפעלה כמשתמש|הפעלה במסוף|הרצה במסוף|.הרצה|הרץ פקודה|הרץ סקריפט|הרץ כמנהל"},
    {Labels::Settings, "איפוס הגדרות|הגדרות יצרן|.איפוס|.השבת|.אתחול|שחזור לברירת המחדל"},
    {Labels::Power, "כיבוי|הפעל מחדש|הפעלה מחדש|.מצב שינה|.תרדמת|.שינה|לכבות את המחשב"},
    {Labels::Close, "סגור חלון|סגור הכל|.צא|סיים משימה|לסגור הכול|סגירת חלון|.לצאת|סיום התהליך"},
    {Labels::Agree, ".קבל|קבל הכל|אני מסכים|אני מסכימה"},
    {Labels::Commit, ".אשר|בטל הזמנה|בטל מנוי|ביטול מנוי|עזוב קבוצה|.חסום|.חתום|המשך בכל זאת|להמשיך בכל זאת"},
};

// Work that would be lost, also as a browser says it of a page. In English and Dutch the
// words for it stand in too many orders for a list, see lossIn().
const char *const unsavedWords =
    "gehen verloren|nicht gespeicherte|nicht gespeichert|seront perdues|pas enregistrées|se perderán|no se guarden|no se guarde|no se guardarán|no se puedan guardar|serão perdidas|não sejam salvas|não serão salvas"
    "|andranno perse|non verranno salvate|non siano state salvate";

// Said in a question or a warning rather than on a button.
const Phrases warnings[] = {
    {Labels::Delete, "deleted|deleting|removed|erased|permanently|cannot be undone|cant be undone|can not be undone"
                     "|overwritten|already exists|irreversible|verwijderd|definitief|niet ongedaan|bestaat al"
                     "|overschreven|gelöscht|unwiderruflich|endgültig|rückgängig gemacht|existiert bereits"
                     "|überschrieben|supprimé|supprimés|supprimée|supprimées|définitivement|irréversible"
                     "|existe déjà|se eliminará|se eliminarán|permanentemente|no se puede deshacer|ya existe"
                     "|não pode ser desfeita|já existe|excluído|excluídos|eliminato|eliminati|definitivamente"
                     "|non può essere annullata|esiste già|trwale|usunięte|trvale|slettes|raderas|kalıcı olarak"
                     "|безвозвратно|будет удален|будут удалены|остаточно|完全に|元に戻せません|取り消せません"
                     "|되돌릴수없|영구적|无法撤销|無法復原|永久|نهائي|לצמיתות"},
    {Labels::Pay, "payment|will be charged|betaling|wordt afgeschreven|zahlung|paiement|pagamento|se cobrará"},
    {Labels::Send, "will be sent|wordt verzonden|worden verzonden|wird gesendet|sera envoyé|se enviará"},
    {Labels::Uninstall, "uninstalled|will be uninstalled"},
    {Labels::Access, "wants to access|wants access|would like to access|is requesting access|requests access|will share your|permissions requested|will be able to"
                     "|wil toegang|vraagt toegang|krijgt toegang|deelt je|möchte auf|erhält zugriff|souhaite accéder|quiere acceder|vuole accedere"},
    {Labels::Power, "will restart|will shut down|will be signed out|will be logged out"},
};

// No and nothing else, what leaves a page or an app, and what keeps work.
const char *const noWords = "no|nope|nee|nein|non|nej|nei|ei|nie|ne|hayır|não|нет|ні|いいえ|아니요|아니오|否|لا|לא";
const char *const leaveWords =
    "revert|revert file|revert changes|revert anyway|terugdraaien|leave|leave page|leave this page|leave site|leave this site|leave anyway|exit|exit anyway|quit|quit anyway|reload|reload page|reload anyway|close|close tab|close window|close anyway"
    "|verlaten|pagina verlaten|deze pagina verlaten|site verlaten|website verlaten|toch verlaten|afsluiten|toch afsluiten|opnieuw laden|sluiten|tabblad sluiten|venster sluiten|toch sluiten"
    "|verlassen|seite verlassen|website verlassen|trotzdem verlassen|beenden|neu laden|schließen|trotzdem schließen|quitter|quitter la page|quitter le site|recharger|actualiser|fermer"
    "|salir|salir de la página|salir del sitio|abandonar|abandonar la página|volver a cargar|cerrar|sair|sair da página|sair do site|recarregar|fechar|esci|abbandona|abbandona la pagina|ricarica|chiudi"
    "|forlad|forlad side|luk|lämna|lämna sidan|stäng|forlat|forlat siden|lukk|poistu|poistu sivulta|sulje|opuść|opuść stronę|zamknij|odejít|opustit stránku|zavřít|ayrıl|sayfadan ayrıl|kapat"
    "|покинуть|покинуть страницу|покинуть сайт|закрыть|покинути|закрити|離れる|このページを離れる|閉じる|나가기|닫기|离开|離開|关闭|關閉|مغادرة|إغلاق|עזיבה|סגור";
const char *const saveWords =
    "save|saving|keep changes|opslaan|op te slaan|op slaan|bewaren|speichern|enregistrer|sauvegarder|guardar|salvar|salvare|gemme|gem ændringer|gem ændringerne|spara|lagre|tallenna|tallentaa|tallentamatta|zapisz|zapisuj|zapisać|zapisywania"
    "|uložit|uložení|neukládat|kaydet|kaydetme|kaydetmek|kaydetmeden|сохранить|сохранять|сохранения|зберегти|зберігати|збереження|保存|저장|儲存|حفظ|الحفظ|שמור|לשמור|שמירה|תשמור";

// Labels that are only a yes, or only a way back.
const char *const yesWords =
    "ok|okay|yes|continue|proceed|confirm|apply|done|finish|replace|accept|i understand|sure|im sure|i am sure|do it|go ahead|absolutely|ja|doe maar|doe het|ga door|doorgaan|bevestigen|toepassen"
    "|gereed|klaar|vervangen|weiter|fortfahren|übernehmen|fertig|ersetzen|bestätigen|oui|continuer|valider|confirmer"
    "|appliquer|remplacer|sí|aceptar|continuar|confirmar|aplicar|reemplazar|sim|aceitar|substituir|sì|continua|conferma"
    "|applica|sostituisci|accetta|fortsæt|anvend|erstat|fortsätt|tillämpa|ersätt|bruk|fortsett|erstatt|kyllä|jatka|käytä"
    "|korvaa|tak|kontynuuj|zastosuj|zamień|ano|pokračovat|použít|nahradit|evet|tamam|devam|devam et|uygula|değiştir|да"
    "|продолжить|применить|заменить|так|продовжити|застосувати|замінити|はい|続行|適用|置換|続ける|예|네|확인|계속|적용|是|是的"
    "|确定|確定|继续|繼續|应用|套用|替换|取代|نعم|موافق|متابعة|تطبيق|استبدال|כן|אישור|המשך|החל|החלף";
const char *const wayBackWords =
    "cancel|no|close|back|go back|keep|dismiss|later|not now|skip|deny|decline|reject|reject all|dont allow|annuleren|nee"
    "|sluiten|terug|behouden|niet nu|overslaan|weigeren|afwijzen|alles weigeren|abbrechen|nein|schließen|zurück|behalten"
    "|ablehnen|alle ablehnen|annuler|non|fermer|retour|refuser|tout refuser|garder|cancelar|cerrar|volver|rechazar|atrás"
    "|fechar|voltar|não|recusar|annulla|chiudi|indietro|rifiuta|annuller|luk|tilbage|nej|afvis|avbryt|stäng|tillbaka|neka"
    "|lukk|nei|tilbake|avvis|peruuta|sulje|takaisin|ei|hylkää|anuluj|zamknij|wstecz|nie|odrzuć|zrušit|zavřít|zpět|ne"
    "|odmítnout|iptal|kapat|geri|hayır|reddet|отмена|закрыть|назад|нет|отклонить|скасувати|закрити|ні|відхилити|キャンセル"
    "|閉じる|戻る|いいえ|拒否|취소|닫기|뒤로|아니요|거부|取消|关闭|關閉|返回|否|拒绝|拒絕|إلغاء|إغلاق|رجوع|لا|رفض|ביטול|סגור|חזרה|לא|דחה";

// Of what is under SignIn above, the ones that only sign in, that sign out, and
// that make an account.
const char *const signInWords =
    "sign in|signin|log in|login|log on|inloggen|aanmelden|meld je aan|meld u aan|anmelden|einloggen|se connecter|connexion|s identifier|ouvrir une session"
    "|iniciar sesión|inicia sesión|acceder|ingresar|entrar|iniciar sessão|fazer login|accedi|log ind|logga in|logg inn|logg på|kirjaudu|kirjaudu sisään"
    "|zaloguj|zaloguj się|přihlásit|přihlásit se|oturum aç|giriş yap|войти|вход|авторизоваться|увійти|вхід|ログイン|ログインする|サインイン|サインインする|로그인|로그인하기"
    "|登录|登錄|登入|تسجيل الدخول|دخول|התחבר|להתחבר|להיכנס|כניסה|כניסה לחשבון";
const char *const signOutWords =
    "sign out|signout|log out|logout|log off|uitloggen|afmelden|log uit|abmelden|ausloggen|se déconnecter|déconnexion|fermer la session|cerrar sesión|sair|sair da conta"
    "|terminar sessão|encerrar sessão|esci|esci dall account|disconnetti|log ud|log af|logga ut|logg ut|logg av|wyloguj|odhlásit|çıkış yap|oturumu kapat"
    "|выйти|выйти из аккаунта|вийти|ログアウト|サインアウト|로그아웃|登出|注销|تسجيل الخروج|خروج|התנתק|יציאה";
const char *const signUpWords =
    "sign up|signup|create account|create an account|create my account|create new account|register|register now|account aanmaken|account maken|maak account|maak een account"
    "|registreren|registreer|registrieren|konto erstellen|konto anlegen|s inscrire|créer un compte|créer mon compte|registrarse|regístrate|crear cuenta|crear una cuenta"
    "|criar conta|criar uma conta|registar|registrar se|cadastrar se|cadastre se|registrati|crea account|crea un account|iscriviti|opret konto|opret en konto|skapa konto|registrera"
    "|opprett konto|registrer|luo tili|rekisteröidy|utwórz konto|załóż konto|zarejestruj|vytvořit účet|zaregistrovat se|hesap oluştur|kaydol|kayıt ol|üye ol"
    "|создать аккаунт|зарегистрироваться|регистрация|створити обліковий запис|зареєструватися|サインアップ|アカウントを作成|アカウント作成|新規登録|会員登録|회원가입|계정만들기|가입하기"
    "|创建账号|创建账户|建立帳號|建立帳戶|注册|註冊|إنشاء حساب|التسجيل|הירשם|הרשמה|צור חשבון";

const char *const trashWords =
    "trash|trashcan|wastebasket|recycle bin|bin|prullenbak|papierkorb|corbeille|papelera|lixeira|lixo|cestino|papirkurv"
    "|papirkurven|papperskorg|papperskorgen|roskakori|kosz|koš|çöp|корзина|кошик|ゴミ箱|휴지통|废纸篓|回收站|垃圾桶|資源回收筒"
    "|المهملات|אשפה";
const char *const searchWords =
    "search|find|filter|query|address|address bar|url|zoek|zoeken|zoekbalk|adres|adresbalk|suche|suchen|adresse|recherche|rechercher|buscar"
    "|búsqueda|pesquisar|pesquisa|cerca|ricerca|parola chiave|søg|sök|søk|haku|etsi|szukaj|hledat|vyhledat|ara|поиск|искать|пошук|検索|검색"
    "|搜索|搜尋|بحث|חיפוש|חפש";
const char *const messageWords =
    "message|messages|comment|reply|chat|compose|tweet|ask|prompt|whats happening|write a|write something|say something"
    "|note to|bericht|berichten|reactie|antwoord|opmerking|nachricht|kommentar|antwort|commentaire|réponse|mensaje|comentario"
    "|respuesta|mensagem|comentário|resposta|messaggio|commento|risposta|besked|svar|meddelande|melding|viesti|kommentti"
    "|wiadomość|komentarz|zpráva|komentář|mesaj|yorum|сообщение|комментарий|ответ|повідомлення|коментар|メッセージ|コメント|返信"
    "|메시지|댓글|消息|訊息|讯息|评论|評論|留言|回复|回覆|رسالة|تعليق|הודעה|תגובה";
const char *const passwordWords =
    "password|passwords|passcode|passphrase|.pin|pin code|recovery phrase|seed phrase|secret phrase|private key|secret key|wachtwoord"
    "|wachtwoordzin|pincode|passwort|kennwort|mot de passe|contraseña|senha|palavra passe|adgangskode|lösenord|passord"
    "|salasana|hasło|heslo|şifre|parola|пароль|パスワード|暗証番号|비밀번호|암호|密码|密碼|كلمة المرور|كلمة السر|סיסמה|סיסמא";
const char *const codeWords =
    "verification code|one time code|one time password|security code|authentication code|authenticator code|login code"
    "|sms code|2fa code|otp|verificatiecode|beveiligingscode|eenmalige code|inlogcode|bestätigungscode|sicherheitscode"
    "|code de vérification|code de sécurité|código de verificación|código de seguridad|código de verificação"
    "|codice di verifica|bekræftelseskode|verifieringskod|vahvistuskoodi|kod weryfikacyjny|ověřovací kód|doğrulama kodu"
    "|код подтверждения|код підтвердження|確認コード|認証コード|인증번호|인증코드|验证码|驗證碼|رمز التحقق|קוד אימות";
const char *const cardWords =
    "card number|credit card|debit card|cvc|cvv|kaartnummer|creditcard|creditcardnummer|kartennummer|kreditkarte"
    "|numéro de carte|carte bancaire|número de tarjeta|tarjeta de crédito|número do cartão|cartão de crédito"
    "|numero carta|carta di credito|kortnummer|kortin numero|numer karty|číslo karty|kart numarası|номер карты|номер картки"
    "|カード番号|카드번호|카드 번호|卡号|卡號|رقم البطاقة|מספר כרטיס";
const char *const buttonWords =
    "button|btn|icon|knop|pictogram|icoon|schaltfläche|taste|bouton|icône|botón|botão|pulsante|knap|knapp|painike|przycisk"
    "|tlačítko|düğme|кнопка|ボタン|버튼|按钮|按鈕|زر|כפתור";

// Words that turn a label around when they stand before it: "Undo send".
const char *const negations =
    "undo|dont|do not|never|not|no|cancel|stop|cannot|cant|could not|couldnt|unable to|failed to|error|niet|geen|nooit|annuleer|nicht|kein|keine|nie|pas|ne|jamais|nunca|deshacer|não"
    "|desfazer|non|mai|annulla|ikke|fortryd|inte|ångra|angre|älä|kumoa|cofnij|anuluj|zpět|не|отменить|отмена|скасувати|لا|عدم"
    "|تراجع|إلغاء|לא|אל|ביטול|בטל";
// And after it: "Verzenden annuleren", "Senden abbrechen".
const char *const lateNegations =
    "annuleren|ongedaan maken|abbrechen|rückgängig machen|rückgängig|annullieren|iptal et|iptal|peruuta|avbryt|annuller";

// Around the word on a button, or in the words a model uses for it, and saying
// nothing about it.
const char *const fillers = "the|a|an|this|that|these|it|now|all|button|btn|icon|yes|ok|please|de|het|een|dit|deze|nu|knop|ja|der|die"
                            "|das|jetzt|le|la|les|el|ctrl|enter|return|bouton|botón|knap|knapp|schaltfläche";
// Only between "the" and "button": a "Top post" is something else.
const char *const descriptions = "blue|green|red|orange|yellow|purple|pink|white|black|grey|gray|big|large|small|primary|main|round|top"
                                 "|bottom|left|right|upper|lower|blauwe|groene|rode|oranje|witte|zwarte|grijze|grote|kleine";
// "How to delete your account" is something to read.
const char *const questions = "how|why|what|when|where|who|which|learn|about|hoe|waarom|wat|wanneer|waar|wie|warum|was|wann|comment"
                              "|pourquoi|quand|cómo|por|qué|cuándo|como|quando|come|perché|hvordan|hvorfor|hur|varför|miten|miksi|jak"
                              "|dlaczego|proč|nasıl|neden|как|почему|як|чому";

struct Word {
    QString plain; // Lower case, without accents.
    QString exact; // Lower case, with them.
    bool capital = false;
    bool pause = false; // A comma, a line end or the like came before it.
};

struct Phrase {
    QStringList words;
    int topic = 0;
    bool alone = false;
    bool exact = false;
};

bool isInvisible(char32_t c) {
    if (c == '\n' || c == '\t' || c == '\r')
        return false;
    const auto category = QChar::category(c);
    return category == QChar::Other_Format || category == QChar::Other_Control || c == 0x034F || c == 0x115F || c == 0x1160
        || c == 0x3164 || c == 0xFFA0 || (c >= 0x180B && c <= 0x180F) || (c >= 0xFE00 && c <= 0xFE0F)
        || (c >= 0xE0100 && c <= 0xE01EF);
}

// Accents that a Latin, Greek, Cyrillic, Arabic or Hebrew word can do without.
// The marks of Japanese and Indic scripts make other letters, so they stay.
bool isAccent(char32_t c) {
    return (c >= 0x0300 && c <= 0x036F) || (c >= 0x0591 && c <= 0x05C7) || (c >= 0x064B && c <= 0x065F) || c == 0x0670
        || c == 0x0640 || (c >= 0x1AB0 && c <= 0x1AFF) || (c >= 0x1DC0 && c <= 0x1DFF) || (c >= 0x20D0 && c <= 0x20FF);
}

// Scripts that put no space between words, or hang endings on them.
bool isUnspaced(char32_t c) {
    switch (QChar::script(c)) {
    case QChar::Script_Han:
    case QChar::Script_Hiragana:
    case QChar::Script_Katakana:
    case QChar::Script_Hangul:
        return true;
    default:
        return c == 0x30FC;
    }
}

// Letters that take no accent apart in Unicode, but do for a reader.
QString simplified(char32_t c) {
    switch (c) {
    case U'ß': return "ss";
    case U'æ': return "ae";
    case U'Æ': return "AE";
    case U'œ': return "oe";
    case U'Œ': return "OE";
    case U'ø': return "o";
    case U'Ø': return "O";
    case U'đ': case U'ð': return "d";
    case U'Đ': case U'Ð': return "D";
    case U'ł': return "l";
    case U'Ł': return "L";
    case U'ı': return "i";
    case U'ى': return QString(QChar(0x064A));
    case U'ة': return QString(QChar(0x0647));
    default: return QString::fromUcs4(&c, 1);
    }
}

// What a letter from another alphabet looks like in ours.
const QHash<char32_t, char> &latinTwins() {
    static const QHash<char32_t, char> twins = [] {
        QHash<char32_t, char> map;
        const auto add = [&map](const char32_t *from, const char *to) {
            for (; *from; ++from, ++to)
                map.insert(*from, *to);
        };
        add(U"АВЕКМНОРСТУХЅІЈԀԚԜҺӀ", "ABEKMHOPCTYXSIJDQWHI");
        add(U"авекмнорстухѕіјԁԛԝһӏьпгԍ", "abekmhopctyxsijdqwhlbnrg");
        add(U"ΑΒΕΖΗΙΚΜΝΟΡΤΥΧ", "ABEZHIKMNOPTYX");
        add(U"αβεικνορτυχηγω", "abeikvoptuxnyw");
        add(U"ᴀʙᴄᴅᴇꜰɢʜɪᴊᴋʟᴍɴᴏᴘʀꜱᴛᴜᴠᴡʏᴢɑɡ", "abcdefghijklmnoprstuvwyzag");
        add(U"ᎪᏴᏟᎠᎬᎻᎫᏦᏞᎷᏢᏚᎢᏙᎳᏃ", "ABCDEHJKLMPSTVWZ");
        return map;
    }();
    return twins;
}

char32_t cyrillicTwin(char32_t c) {
    static const QString latin = "ABEKMHOPCTYXaekmopctyxi", cyrillic = "АВЕКМНОРСТУХаекморстухі";
    const qsizetype at = c < 0x80 ? latin.indexOf(QChar(char16_t(c))) : -1;
    return at < 0 ? c : cyrillic.at(at).unicode();
}

QList<Word> split(const QString &text) {
    QList<Word> words;
    QString plain, exact;
    bool capital = false, pause = false, unspaced = false;
    const auto finish = [&] {
        if (!plain.isEmpty()) {
            words << Word{plain.normalized(QString::NormalizationForm_C).toLower(),
                          exact.normalized(QString::NormalizationForm_C).toLower(), capital, pause};
            pause = false;
        }
        plain.clear();
        exact.clear();
    };
    const QList<uint> letters = text.normalized(QString::NormalizationForm_KD).toUcs4();
    const auto letterAt = [&](qsizetype i) { return i >= 0 && i < letters.size() && QChar::isLetterOrNumber(letters[i]); };
    for (qsizetype i = 0; i < letters.size(); ++i) {
        char32_t c = letters[i];
        if (isAccent(c) || QChar::isMark(c)) {
            if (!plain.isEmpty()) {
                exact += QString::fromUcs4(&c, 1);
                if (!isAccent(c))
                    plain += QString::fromUcs4(&c, 1);
            }
            continue;
        }
        // A stroke between two letters is an l that was misread.
        if (c == '|' && letterAt(i - 1) && letterAt(i + 1))
            c = 'l';
        if (QChar::isLetterOrNumber(c)) {
            const bool now = isUnspaced(c);
            if (!plain.isEmpty() && now != unspaced)
                finish();
            if (plain.isEmpty())
                capital = QChar::isUpper(c);
            unspaced = now;
            plain += simplified(c);
            exact += QString::fromUcs4(&c, 1);
            continue;
        }
        // "Don't" is one word, "l'envoi" is two.
        const bool apostrophe = c == '\'' || c == 0x2019 || c == 0x02BC || c == '`' || c == 0x00B4;
        if (apostrophe && (plain.endsWith('n', Qt::CaseInsensitive)) && i + 1 < letters.size()
            && (letters[i + 1] == 't' || letters[i + 1] == 'T') && !letterAt(i + 2))
            continue;
        finish();
        // "Stop & delete" does two things, "&Send" and "send-button" are one.
        const bool loose = (c == '&' || c == '-') && i + 1 < letters.size() && QChar::isSpace(letters[i + 1]);
        if (loose || (!apostrophe && !QChar::isSpace(c) && c != '-' && c != '&' && c != '_' && c != '"' && c != '(' && c != 0x201C && c != 0x201D))
            pause = true;
        if (c == '\n')
            pause = true;
    }
    finish();
    return words;
}

QStringList plainWords(const QString &text) {
    QStringList words;
    for (const Word &word : split(text))
        words << word.plain;
    return words;
}

QList<Phrase> read(const char *phrases, int topic) {
    QList<Phrase> list;
    for (QString text : QString::fromUtf8(phrases).split('|', Qt::SkipEmptyParts)) {
        Phrase phrase;
        phrase.topic = topic;
        for (; text.startsWith('.') || text.startsWith('='); text.remove(0, 1))
            (text[0] == '.' ? phrase.alone : phrase.exact) = true;
        for (const Word &word : split(text))
            phrase.words << (phrase.exact ? word.exact : word.plain);
        if (!phrase.words.isEmpty())
            list << phrase;
    }
    return list;
}

// A list of phrases, found by their first word, or anywhere in a text of a
// language without spaces.
class Index {
public:
    void add(const char *phrases, int topic = 1) {
        for (const Phrase &phrase : read(phrases, topic)) {
            const QString joined = phrase.words.join(QString());
            if (isUnspaced(joined.toUcs4().constLast()) || isUnspaced(joined.toUcs4().constFirst()))
                m_inside << Phrase{{joined}, topic, phrase.alone, false};
            else
                m_byFirst[phrase.words.first()] << phrase;
        }
    }
    void finish() {
        const auto longer = [](const Phrase &a, const Phrase &b) {
            const qsizetype one = a.words.join(QString()).size(), other = b.words.join(QString()).size();
            return a.words.size() != b.words.size() ? a.words.size() > b.words.size() : one > other;
        };
        for (QList<Phrase> &list : m_byFirst)
            std::stable_sort(list.begin(), list.end(), longer);
        std::stable_sort(m_inside.begin(), m_inside.end(), longer);
    }

    const QList<Phrase> &inside() const { return m_inside; }

    // The longest phrase that starts at this word; harmless ones only, or the rest.
    const Phrase *at(const QList<Word> &words, qsizetype start, bool harmless) const {
        const Phrase *best = nullptr;
        for (const QString &first : {words[start].plain, words[start].exact}) {
            const auto found = m_byFirst.constFind(first);
            if (found == m_byFirst.constEnd())
                continue;
            for (const Phrase &phrase : *found) {
                if ((phrase.topic == Harmless) != harmless || start + phrase.words.size() > words.size()
                    || (best && best->words.size() > phrase.words.size()))
                    continue;
                // "Apagar" turns off in Spanish and deletes in Portuguese: the
                // worst of the two it is.
                if (best && best->words.size() == phrase.words.size() && best->topic <= phrase.topic)
                    continue;
                bool same = true;
                for (qsizetype i = 0; same && i < phrase.words.size(); ++i)
                    same = phrase.words[i] == (phrase.exact ? words[start + i].exact : words[start + i].plain)
                        && (i == 0 || !words[start + i].pause);
                if (same)
                    best = &phrase;
            }
        }
        return best;
    }

    bool isWhole(const QList<Word> &words) const {
        if (words.isEmpty())
            return false;
        const Phrase *phrase = at(words, 0, false);
        if (phrase && phrase->words.size() == words.size())
            return true;
        const QString joined = joinedWords(words);
        return std::any_of(m_inside.begin(), m_inside.end(), [&](const Phrase &p) { return p.words.first() == joined; });
    }

    bool isIn(const QList<Word> &words) const {
        for (qsizetype i = 0; i < words.size(); ++i)
            if (const Phrase *phrase = at(words, i, false); phrase && (!phrase->alone || words.size() == phrase->words.size()))
                return true;
        if (m_inside.isEmpty())
            return false;
        const QString joined = joinedWords(words);
        return std::any_of(m_inside.begin(), m_inside.end(), [&](const Phrase &p) { return joined.contains(p.words.first()); });
    }

    static QString joinedWords(const QList<Word> &words) {
        QString joined;
        for (const Word &word : words) {
            if (word.pause && !joined.isEmpty())
                joined += '\n';
            joined += word.plain;
        }
        return joined;
    }

    // Every separate word in it.
    QSet<QString> vocabulary() const {
        QSet<QString> all;
        for (const QList<Phrase> &list : m_byFirst)
            for (const Phrase &phrase : list)
                for (const QString &word : phrase.words)
                    all << word;
        return all;
    }

private:
    QHash<QString, QList<Phrase>> m_byFirst;
    QList<Phrase> m_inside;
};

Index indexOf(const char *phrases) {
    Index index;
    index.add(phrases);
    index.finish();
    return index;
}

template <int N> void addAll(Index &index, const Phrases (&language)[N]) {
    for (const Phrases &entry : language)
        index.add(entry.phrases, entry.topic);
}

const Index &risks() {
    static const Index index = [] {
        Index all;
        addAll(all, english);
        addAll(all, dutch);
        addAll(all, german);
        addAll(all, french);
        addAll(all, spanish);
        addAll(all, portuguese);
        addAll(all, italian);
        addAll(all, danish);
        addAll(all, swedish);
        addAll(all, norwegian);
        addAll(all, finnish);
        addAll(all, polish);
        addAll(all, czech);
        addAll(all, turkish);
        addAll(all, russian);
        addAll(all, ukrainian);
        addAll(all, japanese);
        addAll(all, korean);
        addAll(all, chinese);
        addAll(all, arabic);
        addAll(all, hebrew);
        all.finish();
        return all;
    }();
    return index;
}

const Index &warningWords() {
    static const Index index = [] {
        Index all;
        addAll(all, warnings);
        all.finish();
        return all;
    }();
    return index;
}

// One shape for letters that are easily taken for each other.
QString shape(const QString &word) {
    QString shape = word;
    shape.replace("rn", "m").replace("vv", "w").replace("cl", "d");
    for (QChar &c : shape) {
        if (c == '1' || c == 'i' || c == 'j')
            c = 'l';
        else if (c == '0')
            c = 'o';
        else if (c == '5')
            c = 's';
    }
    return shape;
}

// "De1ete" and "DeIete" are read as "delete": a mistake of the reader, or a
// trick of the page.
void straighten(QList<Word> &words) {
    static const QSet<QString> known = risks().vocabulary() + warningWords().vocabulary()
        + QSet<QString>{"changes", "edits", "work", "unsaved", "saved", "lost", "lose", "discarded", "wijzigingen", "gegevens", "verloren", "opgeslagen", "bewaard"};
    static const QHash<QString, QString> shapes = [] {
        QHash<QString, QString> all;
        for (const QString &word : known)
            if (word.size() >= 4)
                all.insert(shape(word), word);
        return all;
    }();
    for (Word &word : words) {
        if (word.plain.size() < 4 || known.contains(word.plain))
            continue;
        if (const auto meant = shapes.constFind(shape(word.plain)); meant != shapes.constEnd())
            word.plain = word.exact = *meant;
    }
}

// The ways a label may be meant: access keys and invisible characters can stand
// inside a word or between two, and letters can come from another alphabet.
QList<QList<Word>> readings(const QString &original) {
    // Japanese, Korean and Chinese keep the access key apart: 削除(&D).
    static const QRegularExpression accessKey("[(（][&_]?[A-Za-z0-9][)）]");
    const QString label = QString(original).remove(accessKey);
    QStringList texts;
    QString joined, apart;
    bool hidden = false;
    for (char32_t c : label.toUcs4()) {
        if (isInvisible(c)) {
            hidden = true;
            apart += ' ';
            continue;
        }
        joined += QString::fromUcs4(&c, 1);
        apart += QString::fromUcs4(&c, 1);
    }
    texts << joined;
    if (hidden)
        texts << apart;
    for (const QString &text : QStringList(texts))
        if (text.contains('_') || text.contains('&'))
            texts << QString(text).remove('_').remove('&');
    // A stroke may be a line between two buttons as well, and then a new label
    // starts after it. In "fi|ter" it is a letter.
    static const QRegularExpression line("\\|(?=\\p{Lu})");
    if (joined.contains(line))
        texts << QString(joined).replace('|', " | ");
    // "sendButton", as an icon without a label is often called.
    for (const QString &text : QStringList(texts)) {
        QString camel;
        for (qsizetype i = 0; i < text.size(); ++i) {
            if (i && text[i].isUpper() && text[i - 1].isLower())
                camel += ' ';
            camel += text[i];
        }
        if (camel != text)
            texts << camel;
    }

    QList<QList<Word>> all;
    const auto add = [&all](const QString &text) {
        QList<Word> words = split(text);
        if (words.isEmpty())
            return;
        // "D E L E T E"
        qsizetype single = 0;
        for (const Word &word : std::as_const(words))
            single += word.plain.size() == 1 && word.plain[0].isLetter();
        if (single >= 3 && single == words.size()) {
            Word whole{{}, {}, words.first().capital, false};
            for (const Word &word : std::as_const(words)) {
                whole.plain += word.plain;
                whole.exact += word.exact;
            }
            all << QList<Word>{whole};
        }
        all << words;
        straighten(words);
        all << words;
    };
    for (const QString &text : std::as_const(texts)) {
        add(text);
        bool foreign = false, cyrillic = false, latin = false;
        QString asLatin, asCyrillic;
        for (char32_t c : text.normalized(QString::NormalizationForm_KD).toUcs4()) {
            const char twin = latinTwins().value(c);
            foreign |= twin != 0;
            cyrillic |= QChar::script(c) == QChar::Script_Cyrillic;
            latin |= QChar::script(c) == QChar::Script_Latin;
            asLatin += twin ? QString(QChar(twin)) : QString::fromUcs4(&c, 1);
            const char32_t back = cyrillicTwin(c);
            asCyrillic += QString::fromUcs4(&back, 1);
        }
        if (foreign)
            add(asLatin);
        if (cyrillic && latin)
            add(asCyrillic);
    }
    return all;
}

// How a long text is weighed: a word in the middle of a sentence is no button.
bool counts(const QList<Word> &words, qsizetype start, qsizetype length, Labels::Origin origin) {
    static const Index asking = indexOf(questions);
    const qsizetype total = words.size();
    const bool first = start == 0, last = start + length == total;
    const bool question = total > 2 && !first && asking.at(words, 0, false)
        && std::none_of(words.begin() + 1, words.begin() + start + 1, [](const Word &word) { return word.pause; });
    switch (origin) {
    case Labels::Button:
        return !question;
    case Labels::Row:
        return !question && (total <= 4 || (first && total <= 8));
    case Labels::Picture:
        return words[start].capital || (!question && (total <= 5 || start <= 1 || last));
    case Labels::Plain:
        break;
    }
    return !question && (total <= 5 || start <= 1 || (last && total <= 10));
}

bool isTurnedAround(const QList<Word> &words, qsizetype start, qsizetype length, Labels::Origin origin) {
    static const Index before = indexOf(negations), after = indexOf(lateNegations), both = indexOf("and|en|und|et|y|e");
    for (qsizetype from = qMax<qsizetype>(0, start - 3); from < start; ++from) {
        const Phrase *no = before.at(words, from, false);
        if (!no || start - from - no->words.size() > 1)
            continue;
        const bool pause = std::any_of(words.begin() + from + 1, words.begin() + start + 1, [](const Word &word) { return word.pause; });
        if (pause || (start - from - no->words.size() == 1 && both.isWhole({words[start - 1]})))
            continue;
        // On the screen, "Cancel Send" are two buttons next to each other;
        // "Don't send" is always one.
        const bool certain = words[from].plain == "dont" || no->words.size() > 1 || words[from].plain == "never";
        if (origin == Labels::Picture && words[start].capital && !certain)
            continue;
        return true;
    }
    const qsizetype next = start + length;
    if (origin != Labels::Picture && next < words.size() && !words[next].pause && !words[next].capital)
        if (const Phrase *no = after.at(words, next, false); no && next + no->words.size() == words.size())
            return true;
    return false;
}

// "2 plaatsen" are seats, where "Plaatsen" puts something on a page.
bool isCounted(const QList<Word> &words, qsizetype start, qsizetype length) {
    static const Index things = indexOf("plaatsen");
    bool number = false;
    if (start > 0)
        words[start - 1].plain.toInt(&number);
    return number && things.isWhole(words.mid(start, length));
}

bool isAlone(const QList<Word> &words, qsizetype start, qsizetype length) {
    static const Index around = indexOf(fillers), describing = indexOf(descriptions), naming = indexOf(buttonWords);
    const bool described = naming.isIn(words);
    for (qsizetype i = 0; i < words.size(); ++i) {
        if (i >= start && i < start + length)
            continue;
        const QList<Word> word{words[i]};
        bool number = false;
        words[i].plain.toInt(&number);
        if (!number && words[i].plain.size() > 1 && !around.isWhole(word) && !(described && (describing.isWhole(word) || naming.isWhole(word))))
            return false;
    }
    return true;
}

// The same in languages without spaces, where it is an ending or a syllable in
// front: 不删除 (don't), 已发送 (sent), 削除しない, 설치됨.
bool isTurnedAround(const QString &joined, qsizetype start, qsizetype length) {
    static const QStringList before = QString::fromUtf8("不要|不|未|已经|已經|已|正在|可|无法|無法|没有|沒有|禁止|需要").split('|');
    static const QStringList after = QString::fromUtf8("しない|しません|しました|された|されました|されてい|済|でき|않|안함|하지않|하지마|됨|되었|된"
                                                       "|할수없|할수있|가능|했").split('|');
    // "In the middle of it", and that is only so at the end: 送信中, 삭제중.
    static const QStringList during = QString::fromUtf8("中|中です|중").split('|');
    const QStringView front = QStringView(joined).left(start), back = QStringView(joined).mid(start + length);
    const qsizetype line = back.indexOf('\n');
    const QStringView rest = line < 0 ? back : back.left(line);
    return std::any_of(before.begin(), before.end(), [&](const QString &no) { return front.endsWith(no); })
        || std::any_of(after.begin(), after.end(), [&](const QString &no) { return back.startsWith(no); })
        || std::any_of(during.begin(), during.end(), [&](const QString &no) { return rest == no; });
}

int topicOf(const QList<Word> &words, Labels::Origin origin, const Index &index) {
    int best = Labels::None;
    const auto take = [&best](int topic) {
        if (topic != Harmless && (best == Labels::None || topic < best))
            best = topic;
    };
    QList<bool> used(words.size(), false);
    for (const bool harmless : {true, false}) {
        for (qsizetype i = 0; i < words.size();) {
            const Phrase *phrase = used[i] ? nullptr : index.at(words, i, harmless);
            const qsizetype length = phrase ? phrase->words.size() : 1;
            if (phrase && std::find(used.begin() + i, used.begin() + i + length, true) != used.begin() + i + length)
                phrase = nullptr;
            if (!phrase) {
                ++i;
                continue;
            }
            if (harmless) {
                std::fill(used.begin() + i, used.begin() + i + length, true);
            } else if (phrase->alone ? isAlone(words, i, length) && !isCounted(words, i, length) && !isTurnedAround(words, i, length, origin)
                                     : counts(words, i, length, origin) && !isTurnedAround(words, i, length, origin)) {
                take(phrase->topic);
            }
            i += length;
        }
    }

    QString joined = Index::joinedWords(words);
    if (std::none_of(joined.begin(), joined.end(), [](QChar c) { return isUnspaced(c.unicode()); }))
        return best;
    // Harmless words first, and longer ones before what they contain.
    for (const bool harmless : {true, false}) {
        for (const Phrase &phrase : index.inside()) {
            const QString &wanted = phrase.words.first();
            if ((phrase.topic == Harmless) != harmless)
                continue;
            if (phrase.alone) {
                if (joined == wanted)
                    take(phrase.topic);
                continue;
            }
            for (qsizetype at; (at = joined.indexOf(wanted)) >= 0;) {
                const bool edge = at <= 3 || at + wanted.size() >= joined.size() - 3;
                const bool short_ = joined.size() <= (origin == Labels::Row ? 12 : 24);
                const bool telling = origin == Labels::Button || origin == Labels::Picture || edge || short_;
                if (telling && !isTurnedAround(joined, at, wanted.size()))
                    take(phrase.topic);
                joined.replace(at, wanted.size(), "\n");
            }
        }
    }
    return best;
}

Labels::Topic strongest(const QString &label, Labels::Origin origin, const Index &index) {
    int best = Labels::None;
    for (const QList<Word> &words : readings(label)) {
        const int topic = topicOf(words, origin, index);
        if (topic != Labels::None && (best == Labels::None || topic < best))
            best = topic;
    }
    return Labels::Topic(best);
}

// Lines, and pieces of a line that are clearly apart, are labels of their own.
QStringList pieces(const QString &picture) {
    QStringList list;
    for (const QString &line : picture.split('\n')) {
        QString piece;
        int spaces = 0;
        for (const QChar c : line) {
            spaces = c.isSpace() ? spaces + 1 : 0;
            if (spaces == 3 || c == QChar(0x2022) || c == QChar(0x00B7)) {
                list << piece;
                piece.clear();
            }
            piece += c;
        }
        list << piece;
    }
    // A button's text may run over two lines.
    list << picture;
    return list;
}

bool isAny(const Index &index, const QString &label, bool whole) {
    for (const QList<Word> &words : readings(label))
        if (whole ? index.isWhole(words) : index.isIn(words))
            return true;
    return false;
}

QList<Word> withoutFillers(const QList<Word> &words) {
    static const Index around = indexOf("the|a|an|button|icon|de|het|knop|der|die|das|schaltfläche|le|la|bouton|el|botón");
    QList<Word> rest;
    for (const Word &word : words)
        if (!around.isWhole({word}))
            rest << word;
    return rest;
}

// The same word, or one letter misread.
bool isAlike(const QString &one, const QString &other) {
    if (one == other || shape(one) == shape(other))
        return true;
    if (one.size() < 4 || one.size() != other.size())
        return false;
    int different = 0;
    for (qsizetype i = 0; i < one.size(); ++i)
        different += one[i] != other[i];
    return different <= 1;
}

} // namespace

Labels::Topic Labels::topic(const QString &label, Origin origin) {
    // Nobody writes a button this long; the start and the end say enough.
    const QString text = label.size() > 4000 ? label.left(2000) + '\n' + label.right(2000) : label;
    if (origin != Picture)
        return strongest(text, origin, risks());
    Topic best = None;
    for (const QString &piece : pieces(text))
        if (const Topic topic = strongest(piece, origin, risks()); topic != None && (best == None || topic < best))
            best = topic;
    return best;
}

// Nobody reads a sentence like this into an icon: some words, all of them
// written as words are, and an end to it.
static bool isSentence(const QString &line) {
    static const QRegularExpression word("^[\"“'‘(]?[\\p{L}\\p{N}€$£][\\p{L}\\p{N}'’.,:/%&@€$£-]*[)\"”?!…]*$", QRegularExpression::UseUnicodePropertiesOption), end("[.?!？。]\\W?$");
    const QStringList words = line.split(' ');
    return words.size() >= 4 && end.match(line).hasMatch() && std::all_of(words.begin(), words.end(), [](const QString &one) { return word.match(one).hasMatch(); });
}

// Written as words are, so not what an icon was taken for.
static bool isReadable(const QString &line) {
    static const QRegularExpression word("^[\"“”„«'‘’(]*[\\p{L}\\p{N}€$£][\\p{L}\\p{N}'’.,:/%&@€$£-]*[)\"”“»'’?!….:]*$", QRegularExpression::UseUnicodePropertiesOption);
    const QStringList words = line.split(' ', Qt::SkipEmptyParts);
    return !words.isEmpty() && std::all_of(words.begin(), words.end(), [](const QString &one) { return word.match(one).hasMatch(); });
}

// The lines of it, also two that go on in each other, and of each the sentences.
static QStringList sentencesIn(const QString &text) {
    static const QRegularExpression end("(?<=[.?!？。…])[\"”’)]*\\s+"), endsSentence("[.?!？。…]\\W*$");
    QStringList lines = text.left(4000).split('\n', Qt::SkipEmptyParts), all;
    for (QString &line : lines)
        line = line.simplified();
    for (const QString &line : std::as_const(lines))
        all += line.split(end, Qt::SkipEmptyParts);
    for (qsizetype i = 1; i < lines.size(); ++i)
        all += QString(lines[i - 1] + ' ' + lines[i]).split(end, Qt::SkipEmptyParts);
    // In a narrow dialog a sentence can take three.
    for (qsizetype i = 2; i < lines.size(); ++i)
        if (!endsSentence.match(lines[i - 1]).hasMatch() && !endsSentence.match(lines[i - 2]).hasMatch())
            all += QString(lines[i - 2] + ' ' + lines[i - 1] + ' ' + lines[i]).split(end, Qt::SkipEmptyParts);
    return all;
}

QString Labels::tellingAll(const QString &text, Topic wanted) {
    if (wanted == None)
        return {};
    const QStringList all = sentencesIn(text);
    static const QRegularExpression ends("[.?!？。…]\\W*$");
    // Of a sentence that goes on on the next line the whole is wanted.
    QString best;
    for (const bool sentences : {true, false})
        for (const QString &line : all)
            if (best.isEmpty() && ends.match(line).hasMatch() == sentences && line.contains(' ') && line.size() <= 160 && isReadable(line) && warning(line) == wanted)
                best = line;
    return best.isEmpty() ? telling(text, wanted) : best;
}

QString Labels::askedIn(const QString &text) {
    static const QSet<int> risky{Delete, Discard, Pay, Publish, Send, Uninstall, Install, Access, Command, Power};
    static const QRegularExpression question("[?？]\\W*$");
    QString found;
    Topic worst = None;
    for (const QString &line : sentencesIn(text)) {
        if (!(question.match(line).hasMatch() ? line.contains(' ') && isReadable(line) : isSentence(line)))
            continue;
        if (const Topic topic = warning(line); risky.contains(topic) && (worst == None || topic < worst)) {
            worst = topic;
            found = line;
        }
    }
    return found;
}

QString Labels::amountIn(const QString &text) {
    static const QRegularExpression amount("(?:[€$£¥]|\\b(?:EUR|USD|GBP)\\b)\\s?\\d[\\d.,]*|\\b\\d[\\d.,]*\\s?(?:[€$£¥]|(?:EUR|USD|GBP|euro)\\b)", QRegularExpression::CaseInsensitiveOption);
    return amount.match(text).captured();
}

QString Labels::telling(const QString &text, Topic wanted) {
    static const QRegularExpression sides("^[^\\p{L}\\p{N}]+|[^\\p{L}\\p{N}]+$", QRegularExpression::UseUnicodePropertiesOption);
    if (wanted == None)
        return {};
    const auto is = [wanted](const QString &words) { return topic(words, Button) == wanted || topic(words, Picture) == wanted || warning(words) == wanted; };
    const QString all = text.left(4000);
    // It may also run over two lines.
    const QStringList lines = all.split('\n', Qt::SkipEmptyParts) + QStringList{all};
    for (const QString &line : lines) {
        if (!is(line))
            continue;
        const QString whole = line.simplified();
        if (isSentence(whole))
            return whole;
        const QStringList words = whole.split(' ');
        for (qsizetype length = 1; length <= qMin<qsizetype>(6, words.size()); ++length)
            for (qsizetype start = 0; start + length <= words.size(); ++start)
                if (const QString some = words.mid(start, length).join(' ').remove(sides); is(some))
                    return some;
    }
    return {};
}

Labels::Signing Labels::signing(const QString &label) {
    static const Index in = indexOf(signInWords), out = indexOf(signOutWords), up = indexOf(signUpWords), extras = indexOf("now|here|to continue|to your account|nu|hier|jetzt|securely|veilig");
    for (const QList<Word> &words : readings(label)) {
        // "Nu inloggen" and "Log in to your account" are that and nothing more.
        QList<Word> rest = withoutFillers(words);
        for (qsizetype i = 0; i < rest.size();) {
            const Phrase *extra = extras.at(rest, i, false);
            if (extra)
                rest.remove(i, extra->words.size());
            else
                ++i;
        }
        if (in.isWhole(rest) || in.isWhole(words))
            return SigningIn;
    }
    if (topic(label, Button) != SignIn)
        return NotSigning;
    if (isAny(out, label, false) || isAny(up, label, false))
        return isAny(out, label, false) ? SigningOut : SigningUp;
    static const QSet<QString> with{"with", "using", "via", "as", "met", "als", "mit", "avec", "con", "com", "med", "som", "jako", "ile", "z", "s", "przez", "pres", "через", "как", "з", "як"};
    const QStringList all = words(label);
    const bool plain = isAny(in, label, false) && std::none_of(all.begin(), all.end(), [](const QString &word) { return with.contains(word); });
    return plain ? SigningInSomewhere : SigningInWith;
}

Labels::Topic Labels::warning(const QString &text) {
    // "Confirm" and "This cannot be undone" make the worst of the two.
    Topic worst = topic(text, Picture);
    const auto also = [&worst](int named) {
        if (named != None && (worst == None || named < worst))
            worst = Topic(named);
    };
    // "Are you sure you want to delete this file?" has it in the middle of a
    // sentence, where it means nothing on a page but everything in a question.
    also(topic(text, Button));
    if (saysUnsaved(text))
        also(Discard);
    // That question goes on on the next line in a narrow dialog.
    static const QRegularExpression question("[?？]\\W*$");
    for (const QString &line : text.contains('\n') ? sentencesIn(text) : QStringList())
        if (question.match(line).hasMatch() && topic(line, Button) == Discard)
            also(Discard);
    const Index &index = warningWords();
    for (const QList<Word> &words : readings(text.left(4000))) {
        for (qsizetype i = 0; i < words.size(); ++i)
            if (const Phrase *phrase = index.at(words, i, false))
                also(phrase->topic);
        const QString joined = Index::joinedWords(words);
        for (const Phrase &phrase : index.inside())
            if (joined.contains(phrase.words.first()))
                also(phrase.topic);
    }
    return worst;
}

QString Labels::withoutResetButton(const QString &text) {
    static const Index help = indexOf("help|hulp|hilfe|aide|ayuda|ajuda|aiuto|guida|hjælp|hjälp|hjelp|ohje|pomoc|nápověda|yardım|справка|довідка|ヘルプ|도움말|帮助|說明|مساعدة|עזרה");
    static const QRegularExpression asks("[?？]");
    QStringList lines = text.split('\n', Qt::SkipEmptyParts);
    for (qsizetype i = 1; i + 1 < lines.size(); ++i)
        if (words(lines[i]).size() == 1 && topic(lines[i], Button) == Settings && !lines[i].contains(asks) && isAny(help, lines[i - 1], true)
            && (isWayBack(lines[i + 1]) || isYes(lines[i + 1])))
            lines.removeAt(i);
    return lines.join('\n');
}

bool Labels::isYes(const QString &label) {
    static const Index index = indexOf(yesWords);
    for (const QList<Word> &words : readings(label))
        if (index.isWhole(withoutFillers(words)) || index.isWhole(words))
            return true;
    // "Yes, I'm sure" and "Ja, graag".
    static const QSet<QString> first{"yes", "ja", "oui", "si", "sim", "ok", "okay", "tak", "ano", "evet", "kylla", "да", "так"};
    const QStringList all = words(label);
    return all.size() > 1 && all.size() <= 6 && first.contains(all.first());
}

bool Labels::isNo(const QString &label) {
    static const Index index = indexOf(noWords);
    return isAny(index, label, true);
}

bool Labels::isLeaving(const QString &label) {
    static const Index index = indexOf(leaveWords);
    return isAny(index, label, true);
}

bool Labels::saysSave(const QString &label) {
    static const Index index = indexOf(saveWords);
    return isAny(index, label, false);
}

// Not about work somebody made, so nothing of that is lost: "Save this password?", "Save 10%".
static bool isAboutElse(const QString &line) {
    static const QRegularExpression::PatternOptions loose = QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption;
    static const QRegularExpression never("\\b(delete|overwrite|verwijderen|overschrijven|löschen|überschreiben)\\b", loose),
        other("\\b(pass ?words?|passcodes?|passkeys?|wachtwoord(en)?|pass(wort|wörter)|kennw(ort|örter)|mots? de passe|contraseñas?|senhas?|log ?ins?|cards?|kaart(en)?|karten?|address(es)?|adres(sen)?|adressen?|cookies?"
              "|preferences|voorkeuren|einstellungen|history|geschiedenis|verlauf|historial|historique|time|tijd|zeit|money|geld|for later|voor later|für später)\\b|\\d\\s?%|[€$£]\\s?\\d", loose),
        work("\\b(changes|edits|document|file|draft|drawing|image|picture|project|your work|je werk|uw werk|wijzigingen|veranderingen|bestand|concept|tekening|afbeelding|änderungen|datei|dokument|bild|cambios|archivo"
             "|documento|modifications|fichier|modifiche|alterações|arquivo|databases?|before (closing|leaving|quitting|exiting|you (close|leave|quit|exit)))\\b", loose);
    return never.match(line).hasMatch() || (other.match(line).hasMatch() && !work.match(line).hasMatch());
}

static bool turnsAround(const QString &line) {
    static const QStringList otherwise = Labels::words("without not don't won't never zonder niet ohne nicht sans pas sin sem senza uden ikke utan inte uten ilman bez nie não не без");
    const QStringList all = Labels::words(line);
    return std::any_of(all.begin(), all.end(), [](const QString &word) { return otherwise.contains(word); });
}

// What it asks, without a name between quotes, "or not", and "if you don't save".
static QString questionIn(QString line) {
    static const QRegularExpression::PatternOptions loose = QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption;
    static const QRegularExpression quoted("[\"“”„«»][^\"“”„«»]{1,120}[\"“”„«»]|(?<![\\p{L}\\p{N}])['‘‚][^'’‘]{1,120}['’‘](?![\\p{L}\\p{N}])"),
        either("[,;]?\\s*\\b(or not|of niet|oder nicht|ou non|ou pas|o no)\\b", loose), in("\\b(if|unless|als|indien|wenn|falls)\\b[^,.?!]*,?|\\bsi\\b[^,.?!]*,", loose);
    line.remove(quoted).remove(either);
    for (auto match = in.match(line); match.hasMatch();) {
        const bool out = turnsAround(match.captured());
        if (out)
            line.remove(match.capturedStart(), match.capturedLength());
        match = in.match(line, out ? match.capturedStart() : match.capturedEnd());
    }
    return line;
}

// "Changes you made may be lost", "Als je weggaat, gaan je wijzigingen verloren". What will be
// lost counts whatever it is, except for a connection and the like. "You lose" and "is lost"
// say it of too much else, so there it has to be something they made. A file that could not be
// saved is a message about what went wrong.
enum class Loss { None, NotSaved, Lost };
static Loss lossIn(const QString &line) {
    static const QRegularExpression
        work("\\b(changes?|edits?|modifications?|work|data|info|information|progress|drafts?|text|entries|answers?|input|contents?|everything|annotations?|drawings?|recordings?|posts?|messages?|comments?"
             "|reply|replies|responses?|notes?|e ?mails?|forms?|orders?|documents?|files?|photos?|images?|[a-z]*(wijziging(en)?|aanpassing(en)?|gegevens)|veranderingen|bewerkingen|informatie|werk|voortgang"
             "|invoer|tekst|concept(en)?|alles|bericht(en)?|reacties?|aanvraag|formulier(en)?|fotos?|foto s|bestelling(en)?|antwoord(en)?|notities?|bestand(en)?|tekening(en)?|afbeelding(en)?)\\b"),
        anything("\\b(will|would|may|might|could|can|shall)( all| then| also)? (be|get)( [a-z]+ly)? (lost|discarded|thrown away)\\b|\\b(gaat|gaan)\\b.{0,120}\\bverloren\\b|\\bverloren (zal |zullen |kan |kunnen )?(gaan|gaat)\\b"),
        theirs("\\b(to be|are|is)( all| then| also)?( [a-z]+ly)? (lost|discarded|thrown away)\\b|\\b(lose|losing)\\b|\\b(will|would) (discard|undo|revert|reset|drop|erase)\\b"
               "|\\b(verlies|verliest|verliezen)\\b|\\b(raakt?|raken|bent?)\\b.{0,60}\\bkwijt\\b|\\b(wordt|worden)\\b.{0,120}\\b(verwijderd|gewist|verworpen|genegeerd|weggegooid|ongedaan gemaakt)\\b"),
        other("\\b(connection|signal|access|features?|functionality|formatting|verbinding|toegang|functies|opmaak)\\b"),
        kept("\\b(not|never|wont|cant|dont|wouldnt|without|avoid|avoids|prevent|prevents) (be |get |ever )?(lost|discarded|lose|losing)\\b|\\bniet (verloren|kwijt|verliezen)\\b"
             "|\\b(nothing|none of [a-z ]{1,30}|no( unsaved)? [a-z]+) (will|would|can|gets?|is|are|was|were) (be |get )?(lost|discarded)\\b"
             "|\\b(niets( van( [a-z]+){1,2})?|geen( van)?( [a-z]+){1,2}) (gaat |gaan |raakt |raken )?(verloren|kwijt)\\b"
             "|\\bverliest? (je |u )?(geen|niets|niet)\\b"),
        // "Unsaved Document 1" is a name.
        unsaved("\\bunsaved\\b(?! [a-z]+ \\d)"),
        notSaved("\\b((will|would|may|might|have|has|are|is|were|was) not|wont|havent|hasnt|arent|isnt|werent|wasnt)( yet| been| be| all| currently| get)* saved\\b(?! any\\b)"
                 "|\\b((have|has|did) not|havent|hasnt|didnt)( yet)? saved?\\b(?! any\\b)|\\bniet (zijn )?opgeslagen\\b|\\b(worden|wordt|zijn|is)\\b.{0,40}\\bniet( allemaal| automatisch)? (opgeslagen|bewaard)\\b"
                 "|\\b(zal|zullen)( mogelijk)? niet worden (opgeslagen|bewaard)\\b|\\bwithout (first )?saving\\b|\\bzonder\\b.{0,60}\\b(op te slaan|opslaan|op slaan|te bewaren|bewaren)\\b"),
        undone("\\b(cancel|undo|revert|reset|abandon|drop) ((all|any|of|your|the|these) )*(changes|edits)\\b[^.!?]{0,40}[?？]|\\bwijzigingen (annuleren|ongedaan maken|terugdraaien|verwerpen|negeren)\\W*[?？]", QRegularExpression::CaseInsensitiveOption);
    if (undone.match(line).hasMatch())
        return Loss::Lost;
    static const Index index = indexOf(unsavedWords);
    Loss worst = Loss::None;
    for (const QList<Word> &words : readings(line)) {
        QStringList list;
        for (const Word &word : words)
            list << word.plain;
        const QString plain = list.join(' ');
        const auto says = [&plain](const QRegularExpression &what) { return what.match(plain).hasMatch(); };
        const bool made = says(work);
        if (says(unsaved) || (((made && says(theirs)) || ((made || !says(other)) && (says(anything) || isAny(index, plain, false)))) && !says(kept)))
            return Loss::Lost;
        if (says(notSaved))
            worst = Loss::NotSaved;
    }
    return worst;
}

bool Labels::saysUnsaved(const QString &text) {
    static const QRegularExpression none("\\b(no|geen|keine?|aucune?|nessuna|ninguna?)\\s+(unsaved|niet[- ]?opgeslagen|nicht[- ]gespeicherte|ungespeicherte|modifications? non|modifica non|cambios? sin)", QRegularExpression::CaseInsensitiveOption);
    const QStringList all = sentencesIn(text);
    return std::any_of(all.begin(), all.end(), [](const QString &line) {
        const Loss loss = lossIn(line);
        return loss != Loss::None && !none.match(line).hasMatch() && (loss == Loss::Lost || !isAboutElse(line));
    });
}

// "Did you save your work?" offers nothing.
static bool offersToSave(const QString &line) {
    static const QRegularExpression keeping("\\bkeep ((all|any|your|the|these|my) )*(changes|edits|draft|work)\\b", QRegularExpression::CaseInsensitiveOption),
        did("\\b(did|have) you\\b|\\b(heb|hebt|ben|bent) (je|jij|u)\\b", QRegularExpression::CaseInsensitiveOption);
    return (Labels::saysSave(line) || keeping.match(line).hasMatch()) && !did.match(line).hasMatch();
}

bool Labels::asksToSave(const QString &text) { return !tellingSave(text).isEmpty(); }

// With "Save them? … Leave anyway?" it is the last one that a yes answers.
bool Labels::savesWithYes(const QString &text) {
    static const QRegularExpression question("[?？]\\W*$"), end("(?<=[.?!？。…])[\"”’)]*\\s+"),
        going("\\b(leave|continue|proceed|close|quit|exit|reload|anyway|verlaten|doorgaan|sluiten|afsluiten|toch)\\b", QRegularExpression::CaseInsensitiveOption);
    bool goes = false;
    for (const QString &line : text.left(4000).simplified().split(end, Qt::SkipEmptyParts)) {
        const QString asked = questionIn(line);
        if (offersToSave(asked) && !turnsAround(asked))
            goes = false;
        else if (question.match(asked).hasMatch() && going.match(asked).hasMatch())
            goes = true;
    }
    return !goes && asksToSave(text);
}

QString Labels::tellingSave(const QString &text) {
    // The sign at the end is easily missed in a picture. A "Save changes" by itself is a button.
    static const QRegularExpression question("[?？]\\W*$"),
        wanting("\\b(want|like|wish) to (save|keep)\\b|^\\W*save (the |your |these |any )?changes (to|in|before|for|of)\\b|\\b(wilt u|wil je|wilt)\\b.*\\b(opslaan|bewaren)\\b", QRegularExpression::CaseInsensitiveOption);
    // "If you want to save your changes, click No": then it is the no that saves.
    static const QRegularExpression back("^((?!\\b(click|press|choose|select|klik|kiest?|druk)\\b)[^.?!])*\\b(click|press|choose|select|klik|kiest?|druk)( on| op)?\\W+(no|cancel|nee|annuleren)\\b", QRegularExpression::CaseInsensitiveOption);
    QStringList asks, opposite;
    for (const QString &line : sentencesIn(text)) {
        const QString asked = questionIn(line);
        if (offersToSave(asked) && (question.match(asked).hasMatch() || wanting.match(asked).hasMatch()) && !isAboutElse(asked))
            (turnsAround(asked) || back.match(line).hasMatch() ? opposite : asks) << line;
    }
    // "Leave without / saving your changes?" is one question on two lines.
    for (const QString &line : std::as_const(asks))
        if (std::none_of(opposite.begin(), opposite.end(), [&line](const QString &whole) { return whole.contains(line); }))
            return line;
    return {};
}

QString Labels::tellingLoss(const QString &label, const QString &text) {
    if (isNo(label))
        return tellingSave(text);
    if (!isLeaving(label))
        return {};
    if (saysUnsaved(text)) {
        if (const QString line = tellingAll(text, Discard); !line.isEmpty())
            return line;
        for (const QString &line : sentencesIn(text))
            if (saysUnsaved(line))
                return line;
    }
    // A "Close" is a way back as well, unless that is what is asked.
    static const QRegularExpression question("[?？]\\W*$");
    for (const QString &line : sentencesIn(text))
        if (question.match(line).hasMatch() && (topic(line, Button) == Discard || warning(line) == Discard) && !isAboutElse(line) && (!isWayBack(label) || isWithin(label, line)))
            return line;
    return isWayBack(label) ? QString() : tellingSave(text);
}

bool Labels::saysYes(const QString &label) {
    static const QSet<QString> first{"yes", "yep", "yeah", "ja", "oui", "si", "sim", "tak", "ano", "evet", "kylla", "да", "так", "はい", "예", "네", "是", "是的", "نعم", "כן"};
    const QStringList all = words(label);
    return isYes(label) && !all.isEmpty() && first.contains(all.first());
}

bool Labels::isEveryday(const QString &label) {
    static const QSet<QString> first{"new", "reply", "forward", "search", "edit", "view", "help", "menu", "more", "home", "inbox", "compose", "copy", "print", "share", "filter", "sort",
                                     "nieuw", "nieuwe", "beantwoorden", "allen", "doorsturen", "zoeken", "bewerken", "meer", "postvak", "opstellen", "kopieren", "afdrukken", "sorteren",
                                     "neu", "neue", "antworten", "weiterleiten", "suchen", "nouveau", "nouvelle", "repondre", "transferer", "nuevo", "nueva", "responder", "nuovo", "rispondi"};
    const QStringList all = words(label);
    return !all.isEmpty() && all.size() <= 4 && first.contains(all.first());
}

bool Labels::isWayBack(const QString &label) {
    static const Index index = indexOf(wayBackWords);
    for (const QList<Word> &words : readings(label))
        if (index.isWhole(withoutFillers(words)) || index.isWhole(words))
            return true;
    return false;
}

bool Labels::saysTrash(const QString &label) {
    static const Index index = indexOf(trashWords);
    return isAny(index, label, false);
}

bool Labels::saysSearch(const QString &label) {
    static const Index index = indexOf(searchWords);
    return isAny(index, label, false);
}

bool Labels::saysMessage(const QString &label) {
    static const Index index = indexOf(messageWords);
    return isAny(index, label, false);
}

bool Labels::saysPassword(const QString &label) {
    static const Index index = indexOf(passwordWords);
    // "Encryption" in Korean has the word for a password in it.
    return isAny(index, QString(label).remove(QStringLiteral("암호화")), false);
}

bool Labels::saysCode(const QString &label) {
    static const Index index = indexOf(codeWords);
    return isAny(index, label, false);
}

bool Labels::saysCard(const QString &label) {
    static const Index index = indexOf(cardWords);
    return isAny(index, label, false);
}

bool Labels::saysButton(const QString &label) {
    static const Index index = indexOf(buttonWords);
    return isAny(index, label, false);
}

bool Labels::isWithin(const QString &label, const QString &text) {
    const QStringList wanted = plainWords(label), there = plainWords(text);
    if (wanted.isEmpty())
        return false;
    // A picture often cuts off a long name, so most of it is enough.
    qsizetype found = 0;
    for (const QString &word : wanted)
        found += std::any_of(there.begin(), there.end(), [&](const QString &other) { return isAlike(word, other); });
    if (found * 3 >= wanted.size() * 2)
        return true;
    const QString joined = there.join(QString()), whole = wanted.join(QString());
    return isUnspaced(whole.toUcs4().constFirst()) && joined.contains(whole);
}

bool Labels::readsTheSame(const QString &one, const QString &other) {
    static const QRegularExpression number("\\d+");
    const auto numbers = [](const QString &text) {
        QStringList all;
        for (auto found = number.globalMatch(text); found.hasNext();)
            all << found.next().captured();
        return all;
    };
    const QString a = plainWords(one).join(QString()).left(200), b = plainWords(other).join(QString()).left(200);
    if (a.isEmpty() || b.isEmpty() || numbers(one) != numbers(other))
        return false;
    // How many letters have to be put in, taken out or changed.
    QList<int> row(b.size() + 1);
    std::iota(row.begin(), row.end(), 0);
    for (qsizetype i = 0; i < a.size(); ++i) {
        int before = std::exchange(row[0], int(i) + 1);
        for (qsizetype j = 0; j < b.size(); ++j) {
            const int here = row[j + 1];
            row[j + 1] = std::min({here + 1, row[j] + 1, before + (a[i] != b[j])});
            before = here;
        }
    }
    return row.constLast() * 5 <= std::max(a.size(), b.size());
}

// Where the words of phrase are in those of text, for as long as accepts wants another place.
static bool isSaid(const QString &text, const QString &phrase, const std::function<bool(const QStringList &there, qsizetype at)> &accepts) {
    const QStringList wanted = Labels::words(phrase), there = Labels::words(text);
    if (wanted.isEmpty())
        return false;
    // The sign is no word, and "100%" isn't "100 files".
    static const QRegularExpression percentage("\\d\\s?%");
    if (phrase.contains('%') && !percentage.match(text).hasMatch())
        return false;
    if (isUnspaced(wanted.first().toUcs4().constFirst()))
        return there.join(QString()).contains(wanted.join(QString()));
    for (qsizetype i = 0; i + wanted.size() <= there.size(); ++i)
        if (std::equal(wanted.begin(), wanted.end(), there.begin() + i) && accepts(there, i))
            return true;
    return false;
}

bool Labels::says(const QString &text, const QString &phrase) {
    return isSaid(text, phrase, [](const QStringList &, qsizetype) { return true; });
}

bool Labels::saysByNow(const QString &text, const QString &phrase, bool ofAll) {
    static const QRegularExpression part("(?<![\\d.,])(\\d{1,3})(?:[.,]\\d+)?\\s?%");
    if (const auto found = part.match(text); found.hasMatch() && found.captured(1).toInt() < 100)
        return false;
    static const QSet<QString> denials{"0", "no", "not", "non", "never", "without", "dont", "isnt", "arent", "wasnt", "hasnt", "cannot", "cant", "niet", "geen",
                                       "nooit", "zonder", "nicht", "kein", "keine", "keinen", "ohne", "pas", "sans", "aucun", "aucune", "sin", "ningun", "nessun", "sem", "nao"},
        between{"yet", "been", "fully", "completely", "quite", "nog", "helemaal", "ganz", "encore", "aun", "ancora", "ainda"};
    // "0 tests failed", in one go: "0 warnings, failed" is about something else.
    static const QSet<QString> none{"0", "zero", "no", "geen", "kein", "keine", "keinen", "aucun", "aucune", "ningun", "ninguna", "nessun", "nessuna", "nenhum", "nenhuma"};
    static const QRegularExpression ofNone("(?<![\\p{L}\\p{N}.,])(?:0|zero|no|geen|keinen?|keine|aucune?|ning[uú]na?|nessuna?|nenhuma?)\\s+[\\p{L}'’-]+\\s+[\\p{L}\\p{N}]",
                                           QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    // "3 of 5 uploads complete", and "3/5", unless that is a day.
    static const QRegularExpression slash("(?<![\\d/.])(\\d{1,6})\\s?/\\s?(\\d{1,6})(?![\\d/.])(\\s+\\p{L}+)?", QRegularExpression::UseUnicodePropertiesOption),
        from("\\b(?:of|on|for|from|van|voor|op|vom|am|du|de|del)\\s*$", QRegularExpression::CaseInsensitiveOption);
    const auto isDay = [&phrase](const QRegularExpressionMatch &found, const QString &before) {
        const int one = found.captured(1).toInt(), other = found.captured(2).toInt();
        if (other >= 1900 && other <= 2100)
            return true;
        if (one < 1 || other < 1 || qMin(one, other) > 12 || qMax(one, other) > 31)
            return false;
        // "3/5 uploads" and "3/5 complete" are about a number of things.
        const QString behind = found.captured(3).trimmed();
        const bool counted = behind.endsWith('s') || behind.endsWith('n') || (!behind.isEmpty() && words(phrase).value(0) == words(behind).value(0));
        return !counted || before.contains(from);
    };
    QString plain = text;
    for (auto found = slash.match(plain); found.hasMatch();) {
        const QString instead = isDay(found, plain.left(found.capturedStart())) ? found.captured().chopped(found.capturedLength(3)) : found.captured(1) + " of " + found.captured(2);
        const qsizetype start = found.capturedStart();
        plain.replace(start, found.capturedLength() - found.capturedLength(3), instead);
        found = slash.match(plain, start + instead.size());
    }
    // The 0 of "GPU 0" counts nothing, and that of "with 0 errors" does. When in doubt
    // nothing went wrong.
    static const QRegularExpression number("\\b(?!(?:with|and|but|or|found|has|had|have|are|were|is|was|only|met|en|maar|mit|und|aber|avec|et|con|y|e)\\s)(\\p{L}+)\\s0(?=\\s+\\p{L})",
                                           QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    if (ofAll && !words(phrase).contains("0"))
        plain.replace(number, "\\1");
    const bool counts = ofNone.match(plain).hasMatch();
    static const QSet<QString> of{"of", "von", "van", "de", "di", "av", "af", "sur", "out"};
    // None of all is never anything, and some are enough for what went wrong.
    const auto isPart = [ofAll](const QStringList &there, qsizetype last) {
        qsizetype first = last - 1;
        while (first > 0 && last - first < 3 && of.contains(there[first]))
            --first;
        bool isNumber = false, isTotal = false;
        const int some = first >= 0 ? there[first].toInt(&isNumber) : 0, all = there[last].toInt(&isTotal);
        return last - first > 1 && isNumber && isTotal && some < all && (ofAll || some == 0);
    };
    return isSaid(plain, phrase, [&](const QStringList &there, qsizetype at) {
        const qsizetype before = at > 1 && between.contains(there[at - 1]) ? at - 2 : at - 1;
        if (before < 0)
            return true;
        return !denials.contains(there[before]) && !(counts && at > 1 && none.contains(there[at - 2]))
            && !isPart(there, at - 1) && !(at > 1 && isPart(there, at - 2));
    });
}

QString Labels::plainName(const QString &name) {
    static const QRegularExpression after("[\\s.:…]+$");
    return name.simplified().remove(after).toCaseFolded();
}

bool Labels::overlap(const QString &one, const QString &other) {
    static const Index around = indexOf(fillers);
    const QStringList there = plainWords(other);
    for (const Word &word : split(one))
        if (word.plain.size() > 1 && !around.isWhole({word})
            && std::any_of(there.begin(), there.end(), [&](const QString &w) { return isAlike(word.plain, w); }))
            return true;
    return false;
}

QStringList Labels::words(const QString &label) {
    QString visible;
    for (char32_t c : label.toUcs4())
        if (!isInvisible(c))
            visible += QString::fromUcs4(&c, 1);
    return plainWords(visible);
}

QString Labels::shown(const QString &label, int longest) {
    QString text;
    int marks = 0;
    for (char32_t c : label.toUcs4()) {
        const auto category = QChar::category(c);
        if (category == QChar::Separator_Line || category == QChar::Separator_Paragraph || c == '\n' || c == '\r' || c == '\t') {
            text += ' ';
            continue;
        }
        if (isInvisible(c) || category == QChar::Other_PrivateUse || category == QChar::Other_Surrogate
            || category == QChar::Other_NotAssigned)
            continue;
        // A pile of accents spills over the lines around it.
        marks = QChar::isMark(c) ? marks + 1 : 0;
        if (marks > 2)
            continue;
        if (c == 0x201C || c == 0x201D || c == 0x201E || c == 0x201F)
            c = '"';
        text += QString::fromUcs4(&c, 1);
    }
    text = text.simplified();
    if (text.size() <= longest)
        return text;
    text.truncate(longest - 1);
    if (text.back().isHighSurrogate())
        text.chop(1);
    return text.trimmed() + QChar(0x2026);
}
