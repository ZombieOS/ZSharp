#define RYPE_LIBRARY
#define RYPE_EMBEDDED
#include "BootStrap.c"
static V rf_Remainder(V in_digits,V in_divisor);
static V rf_UtcSeconds(V in_date,V in_time);
R_INLINE V rb_Remainder(V in_digits,V in_divisor){
V v_digits=r_string(in_digits);
V v_divisor=r_i64(in_divisor);
V t0=r_isnil(v_divisor);
if(r_si_truth(t0)){
return r_nil();
}
V t1=r_si_eq(v_divisor,r_i(0LL));
V t2=r_i(r_si_truth(t1));
if(!t2.n){
V t3=r_si_gt(v_divisor,r_i(4294967295LL));
t2=r_i(r_si_truth(t3));}
V t4=r_i(r_si_truth(t2));
if(!t4.n){
V t5=r_neg(r_i(4294967295LL));
V t6=r_si_lt(v_divisor,t5);
t4=r_i(r_si_truth(t6));}
if(r_si_truth(t4)){
return r_nil();
}
V t8=bi_len(v_digits);
V v_7=t8;
V v_9=r_i(0LL);
V v_10=r_i(0LL);
V v_11=r_i(1LL);
V t12=bi_byte(v_digits,r_i(0LL));
V t13=r_si_eq(t12,r_i(45LL));
if(r_si_truth(t13)){
V t14=r_neg(r_i(1LL));
v_11=t14;
v_9=r_i(1LL);
}
V t15=r_si_eq(v_9,v_7);
if(r_si_truth(t15)){
return r_nil();
}
V t16=r_neg(r_i(2147483647LL));
V t17=r_si_ge(v_divisor,t16);
V t18=r_i(r_si_truth(t17));
if(t18.n){
V t19=r_si_le(v_divisor,r_i(2147483647LL));
t18=r_i(r_si_truth(t19));}
V t20=r_i(r_si_truth(t18));
if(t20.n){
V t21=r_si_sub(v_7,v_9);
V t22=r_si_ge(t21,r_i(16LL));
t20=r_i(r_si_truth(t22));}
if(r_si_truth(t20)){
V t24=r_si_mod(r_i(10000000000000000LL),v_divisor);
V v_23=t24;
V t26=r_si_sub(v_7,v_9);
V t27=r_si_mod_const(t26,r_i(16LL));
V v_25=t27;
V t28=r_si_gt(v_25,r_i(0LL));
if(r_si_truth(t28)){
V t29=bi_parseDigits(v_digits,v_9,v_25);
v_10=t29;
V t30=r_isnil(v_10);
if(r_si_truth(t30)){
return r_nil();
}
V t31=r_si_mod(v_10,v_divisor);
v_10=t31;
V t32=r_si_add(v_9,v_25);
v_9=t32;
}
for(;;){
V t33=r_si_lt(v_9,v_7);
if(!r_si_truth(t33))break;
V t35=bi_parseDigits(v_digits,v_9,r_i(16LL));
V v_34=t35;
V t36=r_isnil(v_34);
if(r_si_truth(t36)){
return r_nil();
}
V t37=r_si_mul(v_10,v_23);
V t38=r_si_add(t37,v_34);
V t39=r_si_mod(t38,v_divisor);
v_10=t39;
V t40=r_si_add(v_9,r_i(16LL));
v_9=t40;
}
}else{
V t42=r_si_sub(v_7,v_9);
V t43=r_si_sub(t42,r_i(1LL));
V t44=r_si_mod_const(t43,r_i(9LL));
V t45=r_si_add(t44,r_i(1LL));
V v_41=t45;
V t46=bi_parseDigits(v_digits,v_9,v_41);
v_10=t46;
V t47=r_isnil(v_10);
if(r_si_truth(t47)){
return r_nil();
}
V t48=r_si_mod(v_10,v_divisor);
v_10=t48;
V t49=r_si_add(v_9,v_41);
v_9=t49;
for(;;){
V t50=r_si_lt(v_9,v_7);
if(!r_si_truth(t50))break;
V t52=bi_parseDigits(v_digits,v_9,r_i(9LL));
V v_51=t52;
V t53=r_isnil(v_51);
if(r_si_truth(t53)){
return r_nil();
}
V t54=r_si_mul(v_10,r_i(1000000000LL));
V t55=r_si_add(t54,v_51);
V t56=r_si_mod(t55,v_divisor);
v_10=t56;
V t57=r_si_add(v_9,r_i(9LL));
v_9=t57;
}
}
V t58=r_si_mul(v_10,v_11);
return t58;
return r_void();
}
static V rf_Remainder(V in_digits,V in_divisor){
r_enter();
return r_leave(rb_Remainder(in_digits,in_divisor));
}
R_INLINE V rb_UtcSeconds(V in_date,V in_time){
V v_date=r_string(in_date);
V v_time=r_string(in_time);
V t0=bi_len(v_date);
V t1=r_si_ne(t0,r_i(10LL));
V t2=r_i(r_si_truth(t1));
if(!t2.n){
V t3=bi_len(v_time);
V t4=r_si_ne(t3,r_i(8LL));
t2=r_i(r_si_truth(t4));}
if(r_si_truth(t2)){
return r_nil();
}
V t5=bi_byte(v_date,r_i(4LL));
V t6=r_si_ne(t5,r_i(45LL));
V t7=r_i(r_si_truth(t6));
if(!t7.n){
V t8=bi_byte(v_date,r_i(7LL));
V t9=r_si_ne(t8,r_i(45LL));
t7=r_i(r_si_truth(t9));}
if(r_si_truth(t7)){
return r_nil();
}
V t10=bi_byte(v_time,r_i(2LL));
V t11=r_si_ne(t10,r_i(58LL));
V t12=r_i(r_si_truth(t11));
if(!t12.n){
V t13=bi_byte(v_time,r_i(5LL));
V t14=r_si_ne(t13,r_i(58LL));
t12=r_i(r_si_truth(t14));}
if(r_si_truth(t12)){
return r_nil();
}
V t16=bi_parseDigits(v_date,r_i(0LL),r_i(4LL));
V v_15=t16;
V t18=bi_parseDigits(v_date,r_i(5LL),r_i(2LL));
V v_17=t18;
V t20=bi_parseDigits(v_date,r_i(8LL),r_i(2LL));
V v_19=t20;
V t22=bi_parseDigits(v_time,r_i(0LL),r_i(2LL));
V v_21=t22;
V t24=bi_parseDigits(v_time,r_i(3LL),r_i(2LL));
V v_23=t24;
V t26=bi_parseDigits(v_time,r_i(6LL),r_i(2LL));
V v_25=t26;
V t27=r_isnil(v_15);
V t28=r_i(r_si_truth(t27));
if(!t28.n){
V t29=r_isnil(v_17);
t28=r_i(r_si_truth(t29));}
V t30=r_i(r_si_truth(t28));
if(!t30.n){
V t31=r_isnil(v_19);
t30=r_i(r_si_truth(t31));}
if(r_si_truth(t30)){
return r_nil();
}
V t32=r_isnil(v_21);
V t33=r_i(r_si_truth(t32));
if(!t33.n){
V t34=r_isnil(v_23);
t33=r_i(r_si_truth(t34));}
V t35=r_i(r_si_truth(t33));
if(!t35.n){
V t36=r_isnil(v_25);
t35=r_i(r_si_truth(t36));}
if(r_si_truth(t35)){
return r_nil();
}
V t37=r_si_lt(v_15,r_i(1LL));
V t38=r_i(r_si_truth(t37));
if(!t38.n){
V t39=r_si_lt(v_17,r_i(1LL));
t38=r_i(r_si_truth(t39));}
V t40=r_i(r_si_truth(t38));
if(!t40.n){
V t41=r_si_gt(v_17,r_i(12LL));
t40=r_i(r_si_truth(t41));}
V t42=r_i(r_si_truth(t40));
if(!t42.n){
V t43=r_si_lt(v_19,r_i(1LL));
t42=r_i(r_si_truth(t43));}
if(r_si_truth(t42)){
return r_nil();
}
V t44=r_si_lt(v_21,r_i(0LL));
V t45=r_i(r_si_truth(t44));
if(!t45.n){
V t46=r_si_gt(v_21,r_i(23LL));
t45=r_i(r_si_truth(t46));}
V t47=r_i(r_si_truth(t45));
if(!t47.n){
V t48=r_si_lt(v_23,r_i(0LL));
t47=r_i(r_si_truth(t48));}
V t49=r_i(r_si_truth(t47));
if(!t49.n){
V t50=r_si_gt(v_23,r_i(59LL));
t49=r_i(r_si_truth(t50));}
V t51=r_i(r_si_truth(t49));
if(!t51.n){
V t52=r_si_lt(v_25,r_i(0LL));
t51=r_i(r_si_truth(t52));}
V t53=r_i(r_si_truth(t51));
if(!t53.n){
V t54=r_si_gt(v_25,r_i(59LL));
t53=r_i(r_si_truth(t54));}
if(r_si_truth(t53)){
return r_nil();
}
V v_55=r_i(31LL);
V t56=r_si_eq(v_17,r_i(2LL));
if(r_si_truth(t56)){
v_55=r_i(28LL);
V t57=r_si_mod_const(v_15,r_i(4LL));
V t58=r_si_eq(t57,r_i(0LL));
V t59=r_i(r_si_truth(t58));
if(t59.n){
V t60=r_si_mod_const(v_15,r_i(100LL));
V t61=r_si_ne(t60,r_i(0LL));
V t62=r_i(r_si_truth(t61));
if(!t62.n){
V t63=r_si_mod_const(v_15,r_i(400LL));
V t64=r_si_eq(t63,r_i(0LL));
t62=r_i(r_si_truth(t64));}
t59=r_i(r_si_truth(t62));}
if(r_si_truth(t59)){
v_55=r_i(29LL);
}
}else{
V t65=r_si_eq(v_17,r_i(4LL));
V t66=r_i(r_si_truth(t65));
if(!t66.n){
V t67=r_si_eq(v_17,r_i(6LL));
t66=r_i(r_si_truth(t67));}
V t68=r_i(r_si_truth(t66));
if(!t68.n){
V t69=r_si_eq(v_17,r_i(9LL));
t68=r_i(r_si_truth(t69));}
V t70=r_i(r_si_truth(t68));
if(!t70.n){
V t71=r_si_eq(v_17,r_i(11LL));
t70=r_i(r_si_truth(t71));}
if(r_si_truth(t70)){
v_55=r_i(30LL);
}
}
V t72=r_si_gt(v_19,v_55);
if(r_si_truth(t72)){
return r_nil();
}
V t73=r_si_le(v_17,r_i(2LL));
if(r_si_truth(t73)){
V t74=r_si_sub(v_15,r_i(1LL));
v_15=t74;
V t75=r_si_add(v_17,r_i(12LL));
v_17=t75;
}
V t77=r_si_mul(v_15,r_i(365LL));
V t78=r_si_div(v_15,r_i(4LL));
V t79=r_si_add(t77,t78);
V t80=r_si_div(v_15,r_i(100LL));
V t81=r_si_sub(t79,t80);
V t82=r_si_div(v_15,r_i(400LL));
V t83=r_si_add(t81,t82);
V v_76=t83;
V t84=r_si_sub(v_17,r_i(3LL));
V t85=r_si_mul(r_i(153LL),t84);
V t86=r_si_add(t85,r_i(2LL));
V t87=r_si_div(t86,r_i(5LL));
V t88=r_si_add(v_76,t87);
V t89=r_si_add(t88,v_19);
V t90=r_si_sub(t89,r_i(1LL));
V t91=r_si_sub(t90,r_i(719468LL));
v_76=t91;
V t92=r_si_mul(v_76,r_i(86400LL));
V t93=r_si_mul(v_21,r_i(3600LL));
V t94=r_si_add(t92,t93);
V t95=r_si_mul(v_23,r_i(60LL));
V t96=r_si_add(t94,t95);
V t97=r_si_add(t96,v_25);
return t97;
return r_void();
}
static V rf_UtcSeconds(V in_date,V in_time){
r_enter();
return r_leave(rb_UtcSeconds(in_date,in_time));
}
static void r_reset(void){
}
static const char *r_export_list(void){return ""
"Remainder/2\n"
"UtcSeconds/2\n"
;}
static int r_dispatch(const char *name,int argc,V *out){
if(!strcmp(name,"Remainder")){
if(argc!=2)return -2;
*out=rf_Remainder(bi_arg(r_i(0)),bi_arg(r_i(1)));return 0;}
if(!strcmp(name,"UtcSeconds")){
if(argc!=2)return -2;
*out=rf_UtcSeconds(bi_arg(r_i(0)),bi_arg(r_i(1)));return 0;}
return -1;}
RYPE_API int32_t rype_native_Remainder(const char * a0, size_t n_a0, int64_t a1, int64_t *out){
if((!a0&&n_a0)||n_a0>=INT64_MAX)return RYPE_ARGUMENT;
if(!out)return RYPE_ARGUMENT;
V v=rb_Remainder(r_view(a0?a0:"",n_a0),r_i(a1));
if(v.tag==R_NIL)return (1);
if(!r_integral(v)&&!r_floating(v)&&v.tag!=R_BOOL)return (RYPE_RESULT);
v=r_i64(v);
if(v.tag==R_NIL)return (RYPE_RESULT);
*out=(int64_t)v.n;
return (0);
}
RYPE_API int32_t rype_native_UtcSeconds(const char * a0, size_t n_a0, const char * a1, size_t n_a1, int64_t *out){
if((!a0&&n_a0)||n_a0>=INT64_MAX)return RYPE_ARGUMENT;
if((!a1&&n_a1)||n_a1>=INT64_MAX)return RYPE_ARGUMENT;
if(!out)return RYPE_ARGUMENT;
V v=rb_UtcSeconds(r_view(a0?a0:"",n_a0),r_view(a1?a1:"",n_a1));
if(v.tag==R_NIL)return (1);
if(!r_integral(v)&&!r_floating(v)&&v.tag!=R_BOOL)return (RYPE_RESULT);
v=r_i64(v);
if(v.tag==R_NIL)return (RYPE_RESULT);
*out=(int64_t)v.n;
return (0);
}
