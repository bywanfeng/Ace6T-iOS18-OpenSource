/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Append to the staged, address-independent GLINK transport. Only the owner
 * can issue a control command. Never pass a fake request body to send().
 */
int plr_audio_request_intent(QcomGlink *g, QcomGlinkChannel *c);
int plr_audio_request_intent(QcomGlink *g, QcomGlinkChannel *c)
{
    if (!g || !c || !g->version_agreed || g->broken || !g->kick || !g->tx.head ||
        !g->tx.tail || !g->tx.data || g->tx.length < 112 || (g->tx.length & 7u) ||
        ((*g->tx.head | *g->tx.tail) & 7u) || *g->tx.head >= g->tx.length ||
        *g->tx.tail >= g->tx.length || !c->used || !c->up || !c->remote_open ||
        !c->open_acked || by_lcid(g,c->lcid)!=c || by_rcid(g,c->rcid)!=c ||
        __builtin_memcmp(c->name,"fastrpcglink-apps-dsp",sizeof("fastrpcglink-apps-dsp")))
        return QcomGlinkArgument;
    if (c->intent_asked || c->intent_reply!=QcomGlinkIntentNoReply) return QcomGlinkAgain;
    for (unsigned i=0;i<QCOM_GLINK_MAX_REMOTE_INTENTS;++i)
        if (c->remote[i].valid && !c->remote[i].busy && c->remote[i].size>=40) return QcomGlinkAgain;
    barrier();
    int rc=command(g,QCOM_GLINK_RX_INTENT_REQ,c->lcid,40);
    if (rc==QcomGlinkOk) {
        c->intent_asked=1;
        g->kick_pending=0;
        g->kick(g->kick_context);
    }
    return rc;
}
